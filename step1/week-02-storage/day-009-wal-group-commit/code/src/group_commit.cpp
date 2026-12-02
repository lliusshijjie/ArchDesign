#include "mini_wal.hpp"
#include "wal_record.hpp"

#include <cerrno>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace mini_wal {

GroupCommit::GroupCommit(const std::filesystem::path& path, Sync sync)
    : sync_(std::move(sync)) {
    const auto state = recover(path);
    if (state.short_tail) {
        throw std::runtime_error("truncate short WAL tail before appending");
    }
    // Also cover any complete frames left behind by an earlier writer error.
    file_ = detail::open_file(path, true);
    if (state.last_lsn != 0) {
        detail::sync_file(file_.get());
    }
    flush_lsn_ = state.last_lsn;
    worker_ = std::thread([this] { run(); });
}

GroupCommit::~GroupCommit() {
    {
        const std::lock_guard lock(mutex_);
        closing_ = true;
    }
    ready_.notify_one();
    worker_.join();
}

std::future<Lsn> GroupCommit::submit(Put put) {
    Request request{put, {}};
    auto result = request.completion.get_future();
    {
        const std::lock_guard lock(mutex_);
        if (failed_) {
            throw std::logic_error("WAL writer stopped after I/O error");
        }
        if (pending_.size() == max_pending) {
            throw std::runtime_error("WAL queue full");
        }
        pending_.push_back(std::move(request));
    }
    ready_.notify_one();
    return result;
}

std::size_t GroupCommit::sync_count() const { return sync_count_.load(); }

void GroupCommit::run() {
    std::vector<Request> batch;
    for (;;) {
        {
            std::unique_lock lock(mutex_);
            ready_.wait(lock, [&] { return closing_ || !pending_.empty(); });
            if (pending_.empty()) {
                return;
            }
            batch.swap(pending_);
        }
        try {
            flush_batch(batch);
        } catch (...) {
            fail_batch(batch, std::current_exception());
            return;
        }
        batch.clear();
    }
}

void GroupCommit::flush_batch(std::vector<Request>& batch) {
    const Lsn first = flush_lsn_ + 1;
    Lsn next = first;
    for (const auto& request : batch) {
        const auto frame = detail::encode(next++, request.put);
        if (std::fwrite(frame.data(), 1, frame.size(), file_.get()) != frame.size()) {
            throw std::system_error(errno, std::generic_category(), "append WAL");
        }
    }
    if (std::fflush(file_.get()) != 0) {
        throw std::system_error(errno, std::generic_category(), "flush WAL buffer");
    }
    sync_(file_.get());

    flush_lsn_ = next - 1;
    ++sync_count_;
    Lsn committed = first;
    for (auto& request : batch) {
        request.completion.set_value(committed++);
    }
}

void GroupCommit::fail_batch(std::vector<Request>& batch, std::exception_ptr error) {
    {
        const std::lock_guard lock(mutex_);
        failed_ = true;
        for (auto& request : pending_) {
            request.completion.set_exception(error);
        }
        pending_.clear();
    }
    for (auto& request : batch) {
        request.completion.set_exception(error);
    }
}

}  // namespace mini_wal
