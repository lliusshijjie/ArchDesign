#include "scheduler.hpp"

#include <algorithm>

namespace archdesign {

GmpScheduler::GmpScheduler(SchedulerConfig config) : config_(config) {
    const int n = std::max(1, config_.num_p);
    config_.num_p = n;
    for (PId i = 0; i < n; ++i) {
        ps_.emplace_back(i, config_.local_q_cap);
        const MId m = acquire_m();
        ps_.back().set_bound_m(m);
    }
}

MId GmpScheduler::acquire_m() {
    if (!idle_ms_.empty()) {
        const MId m = idle_ms_.front();
        idle_ms_.pop_front();
        return m;
    }
    const MId m = next_mid_++;
    metrics_.max_m_created = std::max(metrics_.max_m_created, next_mid_);
    return m;
}

void GmpScheduler::release_m(MId m) {
    if (m >= 0) idle_ms_.push_back(m);
}

int GmpScheduler::max_spinning_limit() const {
    return std::max(1, config_.num_p / std::max(1, config_.max_spinning_ratio));
}

GId GmpScheduler::spawn(int work_ticks, PId preferred_p) {
    Goroutine g;
    g.remaining_work = std::max(1, work_ticks);
    return spawn_with_events(g, preferred_p);
}

GId GmpScheduler::spawn_with_events(Goroutine spec, PId preferred_p) {
    const GId gid = next_gid_++;
    spec.id = gid;
    spec.state = GState::Runnable;
    spec.wait_reason = WaitReason::None;
    spec.remaining_work = std::max(1, spec.remaining_work);
    gs_[gid] = spec;

    if (preferred_p >= 0 && preferred_p < config_.num_p) {
        if (ps_[static_cast<std::size_t>(preferred_p)].push_local(gid, globrunq_)) {
            ++metrics_.overflow_spills;
        }
    } else {
        const PId target = static_cast<PId>((gid - 1) % config_.num_p);
        if (ps_[static_cast<std::size_t>(target)].push_local(gid, globrunq_)) {
            ++metrics_.overflow_spills;
        }
    }
    return gid;
}

void GmpScheduler::tick() {
    ++now_tick_;
    advance_syscalls();
    run_sysmon();

    const std::vector<GId> woken = netpoller_.poll(now_tick_);
    for (GId gid : woken) {
        ++metrics_.netpoll_wakes;
        enqueue_woken(gid);
    }

    int spinning = 0;
    for (Processor& p : ps_) {
        if (p.status() == PStatus::Syscall) continue;
        if (!p.running_g().has_value()) {
            const std::optional<GId> next = find_runnable(p, spinning);
            if (next.has_value()) {
                Goroutine& g = gs_.at(*next);
                g.state = GState::Running;
                g.slice_ticks = 0;
                g.preempt_flag = false;
                g.last_p = p.id();
                p.set_running_g(*next);
                p.set_status(PStatus::Running);
                p.inc_schedtick();
            } else {
                p.set_status(PStatus::Idle);
            }
        }
        if (p.running_g().has_value()) {
            execute_running(p);
        }
    }
}

int GmpScheduler::run_until_idle(int max_ticks) {
    int ticks = 0;
    while (ticks < max_ticks && !is_idle()) {
        tick();
        ++ticks;
    }
    return ticks;
}

bool GmpScheduler::is_idle() const {
    if (!globrunq_.empty()) return false;
    if (!syscall_gs_.empty()) return false;
    if (netpoller_.waiting_count() > 0) return false;
    for (const Processor& p : ps_) {
        if (p.running_g().has_value() || p.total_local_size() > 0) return false;
        if (p.status() == PStatus::Syscall) return false;
    }
    return true;
}

void GmpScheduler::advance_syscalls() {
    std::vector<GId> still_blocked;
    for (GId gid : syscall_gs_) {
        Goroutine& g = gs_.at(gid);
        --g.syscall_remaining;
        if (g.syscall_remaining <= 0) {
            const MId m = g.blocked_m;
            g.blocked_m = -1;
            g.wait_reason = WaitReason::None;
            // 若原 P 仍在 Syscall 等待该 G，直接归还 P；否则释放 M 并将 G 放回运行队列。
            bool reattached = false;
            if (g.last_p >= 0) {
                Processor& p = ps_[static_cast<std::size_t>(g.last_p)];
                if (p.status() == PStatus::Syscall && p.bound_m() == m) {
                    p.set_status(PStatus::Running);
                    p.reset_syscall_ticks();
                    p.set_running_g(gid);
                    g.state = GState::Running;
                    reattached = true;
                }
            }
            if (!reattached) {
                release_m(m);
                enqueue_woken(gid);
            }
        } else {
            still_blocked.push_back(gid);
        }
    }
    syscall_gs_ = std::move(still_blocked);
}

void GmpScheduler::run_sysmon() {
    for (Processor& p : ps_) {
        if (p.status() == PStatus::Syscall) {
            p.inc_syscall_ticks();
            if (p.syscall_ticks() >= config_.syscall_retake_ticks) {
                // handoffp：解绑被阻塞的 M，让 P 绑定新/空闲 M 继续调度其他 G。
                p.set_bound_m(acquire_m());
                p.set_status(PStatus::Idle);
                p.reset_syscall_ticks();
                ++metrics_.handoffs;
            }
            continue;
        }
        if (p.running_g().has_value()) {
            Goroutine& g = gs_.at(*p.running_g());
            if (g.slice_ticks >= config_.preempt_slice_ticks) {
                g.preempt_flag = true;
                ++g.preempt_count;
                g.state = GState::Runnable;
                g.slice_ticks = 0;
                globrunq_.push_back(g.id);
                p.set_running_g(std::nullopt);
                p.set_status(PStatus::Idle);
                ++metrics_.preemptions;
            }
        }
    }
}

void GmpScheduler::enqueue_woken(GId gid) {
    Goroutine& g = gs_.at(gid);
    g.state = GState::Runnable;
    g.wait_reason = WaitReason::None;
    for (Processor& p : ps_) {
        if (p.status() == PStatus::Idle && !p.running_g().has_value()) {
            if (p.push_local(gid, globrunq_)) ++metrics_.overflow_spills;
            return;
        }
    }
    globrunq_.push_back(gid);
}

std::optional<GId> GmpScheduler::find_runnable(Processor& p, int& spinning_count) {
    // 1. 每调度 global_check_interval 次优先检查全局队列，防止饥饿。
    if (config_.global_check_interval > 0 && p.schedtick() > 0 &&
        p.schedtick() % static_cast<std::uint64_t>(config_.global_check_interval) == 0 &&
        !globrunq_.empty()) {
        const GId gid = globrunq_.front();
        globrunq_.pop_front();
        ++metrics_.global_checks;
        return gid;
    }

    // 2. 本地队列（runnext 优先）。
    if (auto local = p.pop_local(); local.has_value()) return local;

    // 3. 全局队列（批量拉取一部分）。
    if (!globrunq_.empty()) {
        const GId first = globrunq_.front();
        globrunq_.pop_front();
        const std::size_t batch = std::min<std::size_t>(globrunq_.size(), config_.local_q_cap / 2);
        const std::size_t take = std::min<std::size_t>(batch, globrunq_.size() / static_cast<std::size_t>(config_.num_p));
        for (std::size_t i = 0; i < take; ++i) {
            p.push_runq_tail(globrunq_.front(), globrunq_);
            globrunq_.pop_front();
        }
        return first;
    }

    // 4. Work stealing：受 spinning M 上限约束。
    if (spinning_count >= max_spinning_limit()) return std::nullopt;
    ++spinning_count;
    metrics_.max_spinning_observed = std::max(metrics_.max_spinning_observed, spinning_count);

    for (int offset = 1; offset < config_.num_p; ++offset) {
        const PId victim_id = (p.id() + offset) % config_.num_p;
        Processor& victim = ps_[static_cast<std::size_t>(victim_id)];
        std::vector<GId> stolen;
        if (victim.steal_half(stolen) > 0) {
            ++metrics_.steals;
            const GId first = stolen.front();
            for (std::size_t i = 1; i < stolen.size(); ++i) {
                p.push_runq_tail(stolen[i], globrunq_);
            }
            return first;
        }
    }
    return std::nullopt;
}

void GmpScheduler::execute_running(Processor& p) {
    Goroutine& g = gs_.at(*p.running_g());

    // 检查是否到达阻塞 syscall 点。
    if (!g.syscall_done && g.syscall_at_work >= 0 && g.executed_work == g.syscall_at_work) {
        g.syscall_done = true;
        g.state = GState::Waiting;
        g.wait_reason = WaitReason::Syscall;
        g.syscall_remaining = std::max(1, g.syscall_duration);
        g.blocked_m = p.bound_m();
        g.last_p = p.id();
        p.set_running_g(std::nullopt);
        p.set_status(PStatus::Syscall);
        p.reset_syscall_ticks();
        syscall_gs_.push_back(g.id);
        return;
    }

    // 检查是否到达 netpoll 非阻塞 I/O 等待点（不阻塞 M）。
    if (!g.io_wait_done && g.io_wait_at_work >= 0 && g.executed_work == g.io_wait_at_work) {
        g.io_wait_done = true;
        g.state = GState::Waiting;
        g.wait_reason = WaitReason::Netpoll;
        g.io_ready_tick = now_tick_ + std::max(1, g.io_wait_duration);
        p.set_running_g(std::nullopt);
        p.set_status(PStatus::Idle);
        netpoller_.park(g.id, g.io_ready_tick);
        return;
    }

    --g.remaining_work;
    ++g.executed_work;
    ++g.slice_ticks;
    ++g.total_run_ticks;

    if (g.remaining_work <= 0) {
        g.state = GState::Dead;
        g.finish_tick = now_tick_;
        p.set_running_g(std::nullopt);
        p.set_status(PStatus::Idle);
        ++metrics_.completed;
    }
}

const Goroutine& GmpScheduler::goroutine(GId id) const { return gs_.at(id); }
const Processor& GmpScheduler::processor(PId id) const {
    return ps_.at(static_cast<std::size_t>(id));
}
const SchedulerMetrics& GmpScheduler::metrics() const { return metrics_; }
std::size_t GmpScheduler::global_queue_size() const { return globrunq_.size(); }
int GmpScheduler::m_count() const { return next_mid_; }
Tick GmpScheduler::now_tick() const { return now_tick_; }

}  // namespace archdesign
