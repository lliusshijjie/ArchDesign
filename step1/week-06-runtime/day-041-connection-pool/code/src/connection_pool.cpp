#include "connection_pool.hpp"

namespace archdesign {

PooledConnection::PooledConnection(ConnectionPool* pool, PoolEntry* entry, WorkerId worker_id)
    : pool_(pool), entry_(entry), worker_id_(worker_id), closed_(false) {}

PooledConnection::~PooledConnection() { close(-1); }

PooledConnection::PooledConnection(PooledConnection&& other) noexcept
    : pool_(other.pool_),
      entry_(other.entry_),
      worker_id_(other.worker_id_),
      closed_(other.closed_) {
    other.pool_ = nullptr;
    other.entry_ = nullptr;
    other.closed_ = true;
}

PooledConnection& PooledConnection::operator=(PooledConnection&& other) noexcept {
    if (this != &other) {
        close(-1);
        pool_ = other.pool_;
        entry_ = other.entry_;
        worker_id_ = other.worker_id_;
        closed_ = other.closed_;
        other.pool_ = nullptr;
        other.entry_ = nullptr;
        other.closed_ = true;
    }
    return *this;
}

bool PooledConnection::execute(const std::string& query) {
    (void)query;
    if (closed_ || entry_ == nullptr || !entry_->alive) return false;
    return true;
}

void PooledConnection::close(Ms now_ms) {
    if (closed_ || pool_ == nullptr || entry_ == nullptr) return;
    closed_ = true;
    pool_->return_entry(entry_, worker_id_, now_ms);
    pool_ = nullptr;
    entry_ = nullptr;
}

ConnId PooledConnection::id() const { return entry_ == nullptr ? 0 : entry_->id; }

bool PooledConnection::is_closed() const { return closed_; }

ConnectionPool::ConnectionPool(PoolConfig config, Ms initial_now_ms)
    : config_(config), last_now_ms_(initial_now_ms) {
    for (std::size_t i = 0; i < config_.min_idle && i < config_.max_size; ++i) {
        (void)bag_.add(initial_now_ms, 0);
        ++metrics_.created;
    }
}

std::optional<PooledConnection> ConnectionPool::borrow(WorkerId worker_id, Ms now_ms,
                                                       Ms real_wait_ms) {
    {
        std::lock_guard<std::mutex> lock(bag_.mutex());
        last_now_ms_ = now_ms;
    }
    for (int attempt = 0; attempt < static_cast<int>(config_.max_size) + 2; ++attempt) {
        PoolEntry* entry =
            bag_.borrow(worker_id, now_ms, real_wait_ms, true, config_.max_size, metrics_);
        if (entry == nullptr) return std::nullopt;

        bool skip_validation = false;
        bool is_alive = false;
        {
            std::lock_guard<std::mutex> lock(bag_.mutex());
            // 刚使用过的连接跳过探活（HikariCP aliveBypassWindowMs = 500ms）。
            if (entry->use_count > 1 &&
                (now_ms - entry->last_used_at_ms) < config_.alive_bypass_window_ms) {
                ++metrics_.validation_skipped;
                skip_validation = true;
            } else {
                ++metrics_.validation_runs;
                is_alive = entry->alive;
            }
        }
        if (skip_validation || is_alive) {
            return PooledConnection(this, entry, worker_id);
        }

        // 坏连接立即移除并重试获取/新建。
        (void)bag_.remove(entry, metrics_);
    }
    return std::nullopt;
}

std::vector<LeakReport> ConnectionPool::housekeep(Ms now_ms) {
    last_now_ms_ = now_ms;
    std::vector<LeakReport> leaks;
    const auto entries = bag_.snapshot_entries();
    std::size_t total = entries.size();

    for (PoolEntry* e : entries) {
        if (e->state == EntryState::InUse) {
            const Ms held = now_ms - e->borrowed_at_ms;
            if (config_.leak_detection_threshold_ms > 0 &&
                held >= config_.leak_detection_threshold_ms && !e->leak_reported) {
                e->leak_reported = true;
                ++metrics_.leak_warnings;
                leaks.push_back(LeakReport{e->id, e->borrowed_by, held});
            }
            if (config_.max_lifetime_ms > 0 && (now_ms - e->created_at_ms) >= config_.max_lifetime_ms) {
                e->evict_on_return = true;
            }
            continue;
        }

        if (e->state == EntryState::NotInUse) {
            const bool expired_life =
                config_.max_lifetime_ms > 0 && (now_ms - e->created_at_ms) >= config_.max_lifetime_ms;
            const bool expired_idle =
                config_.idle_timeout_ms > 0 && (now_ms - e->last_used_at_ms) >= config_.idle_timeout_ms &&
                total > config_.min_idle;
            if (expired_life || expired_idle) {
                if (bag_.remove(e, metrics_)) --total;
            }
        }
    }

    while (bag_.total_count() < config_.min_idle && bag_.total_count() < config_.max_size) {
        (void)bag_.add(now_ms, 0);
        ++metrics_.created;
    }
    return leaks;
}

std::uint64_t ConnectionPool::register_waiter() { return bag_.register_waiter(); }

std::optional<PooledConnection> ConnectionPool::take_handoff(std::uint64_t waiter_id,
                                                             WorkerId worker_id, Ms now_ms) {
    PoolEntry* entry = bag_.take_handoff(waiter_id, worker_id, now_ms);
    if (entry == nullptr) return std::nullopt;
    return PooledConnection(this, entry, worker_id);
}

bool ConnectionPool::kill_connection(ConnId id) { return bag_.kill(id); }

const PoolMetrics& ConnectionPool::metrics() const { return metrics_; }
std::size_t ConnectionPool::total_count() const { return bag_.total_count(); }
std::size_t ConnectionPool::active_count() const { return bag_.active_count(); }
std::size_t ConnectionPool::idle_count() const { return bag_.idle_count(); }

void ConnectionPool::return_entry(PoolEntry* entry, WorkerId worker_id, Ms now_ms) {
    const Ms ts = (now_ms >= 0) ? now_ms : last_now_ms_;
    (void)bag_.requite(entry, worker_id, ts, metrics_);
}

}  // namespace archdesign
