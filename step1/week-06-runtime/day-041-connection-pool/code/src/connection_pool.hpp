// connection_pool.hpp
//
// RAII 代理连接（PooledConnection）与连接池（验证绕过窗口、泄漏检测、保底空闲与最大寿命）。

#pragma once

#include <optional>
#include <string>
#include <vector>

#include "common.hpp"
#include "concurrent_bag.hpp"

namespace archdesign {

class ConnectionPool;

class PooledConnection {
public:
    PooledConnection(ConnectionPool* pool, PoolEntry* entry, WorkerId worker_id);
    ~PooledConnection();

    PooledConnection(const PooledConnection&) = delete;
    PooledConnection& operator=(const PooledConnection&) = delete;
    PooledConnection(PooledConnection&& other) noexcept;
    PooledConnection& operator=(PooledConnection&& other) noexcept;

    bool execute(const std::string& query);
    void close(Ms now_ms = -1);

    ConnId id() const;
    bool is_closed() const;

private:
    ConnectionPool* pool_ = nullptr;
    PoolEntry* entry_ = nullptr;
    WorkerId worker_id_ = 0;
    bool closed_ = false;
};

class ConnectionPool {
public:
    explicit ConnectionPool(PoolConfig config = {}, Ms initial_now_ms = 0);

    std::optional<PooledConnection> borrow(WorkerId worker_id, Ms now_ms, Ms real_wait_ms = 0);
    std::vector<LeakReport> housekeep(Ms now_ms);

    // 确定性 handoff 辅助接口。
    std::uint64_t register_waiter();
    std::optional<PooledConnection> take_handoff(std::uint64_t waiter_id, WorkerId worker_id,
                                                 Ms now_ms);

    bool kill_connection(ConnId id);
    const PoolMetrics& metrics() const;
    std::size_t total_count() const;
    std::size_t active_count() const;
    std::size_t idle_count() const;

private:
    friend class PooledConnection;
    void return_entry(PoolEntry* entry, WorkerId worker_id, Ms now_ms);

    PoolConfig config_;
    ConcurrentBag bag_;
    PoolMetrics metrics_;
    Ms last_now_ms_ = 0;
};

}  // namespace archdesign
