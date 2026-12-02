// Day 09: single-writer WAL with group commit and prefix recovery.

#pragma once

#include "wal_file.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

namespace mini_wal {

using Lsn = std::uint64_t;

struct Put {
    std::uint32_t key;
    std::uint32_t value;
};

struct Recovery {
    std::map<std::uint32_t, std::uint32_t> values;
    Lsn last_lsn = 0;
    std::uintmax_t valid_bytes = 0;
    bool short_tail = false;
};

Recovery recover(const std::filesystem::path& path);

class GroupCommit {
public:
    using Sync = std::function<void(std::FILE*)>;

    explicit GroupCommit(const std::filesystem::path& path, Sync sync = detail::sync_file);

    ~GroupCommit();

    std::future<Lsn> submit(Put put);

    std::size_t sync_count() const;

private:
    struct Request {
        Put put;
        std::promise<Lsn> completion;
    };

    void run();

    void flush_batch(std::vector<Request>& batch);

    void fail_batch(std::vector<Request>& batch, std::exception_ptr error);

    static constexpr std::size_t max_pending = 64;
    detail::File file_;
    Sync sync_;
    Lsn flush_lsn_ = 0;  // Only the writer thread changes it after startup.
    std::atomic<std::size_t> sync_count_{0};
    std::mutex mutex_;
    std::condition_variable ready_;
    std::vector<Request> pending_;
    bool closing_ = false;
    bool failed_ = false;
    std::thread worker_;
};

}  // namespace mini_wal
