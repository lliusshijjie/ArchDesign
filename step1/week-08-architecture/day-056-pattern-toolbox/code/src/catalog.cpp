// catalog.cpp
//
// Day 56 全 8 周 48 张核心模式卡片目录数据（每周 6 张核心机制卡）。

#include "catalog.hpp"

#include <algorithm>

namespace archdesign {

PatternCatalog::PatternCatalog() {
    cards_ = {
        // Week 1: Storage (Days 1-6)
        {"wal", 1, 1, "Write-Ahead Log", Category::Storage, "durability", "Sequential log before state mutation", {"durability", "recovery", "acid"}, {}},
        {"lsm-tree", 2, 1, "LSM Tree", Category::Storage, "storage-index", "Log-structured merge tree for high write throughput", {"storage", "write-heavy", "compaction"}, {"wal"}},
        {"bplus-tree", 3, 1, "B+ Tree", Category::Storage, "storage-index", "Page-oriented balanced index for read/range queries", {"storage", "read-heavy", "range"}, {"wal"}},
        {"mvcc", 4, 1, "MVCC Snapshot", Category::Storage, "concurrency-control", "Multi-version reads without blocking writers", {"consistency", "transactions", "acid"}, {"wal"}},
        {"txn-2pl", 5, 1, "Two-Phase Locking", Category::Storage, "concurrency-control", "Lock-based serializability protocol", {"consistency", "transactions", "locking"}, {"mvcc"}},
        {"buffer-pool", 6, 1, "Buffer Pool", Category::Storage, "memory-cache", "LRU/Clock page cache over disk pages", {"cache", "performance", "storage"}, {"bplus-tree"}},

        // Week 2: Messaging (Days 8-13)
        {"commit-log", 8, 2, "Append-Only Commit Log", Category::Messaging, "durability", "Partitioned ordered event log", {"messaging", "throughput", "durability"}, {"wal"}},
        {"consumer-group", 9, 2, "Consumer Group Rebalance", Category::Messaging, "sharding", "Partition ownership across consumers", {"messaging", "scale", "rebalance"}, {"commit-log"}},
        {"delivery-semantics", 10, 2, "Idempotent Delivery", Category::Messaging, "reliability", "At-least-once plus dedup for effective exactly-once", {"retry", "idempotency", "reliability"}, {"commit-log"}},
        {"backpressure-pull", 11, 2, "Pull-Based Flow Control", Category::Messaging, "flow-control", "Consumer-paced demand to avoid OOM", {"backpressure", "throughput", "stability"}, {"commit-log"}},
        {"dlq-retry", 12, 2, "Retry & Dead-Letter Queue", Category::Messaging, "reliability", "Delayed retries and poison pill isolation", {"retry", "fault-tolerance", "messaging"}, {"delivery-semantics"}},
        {"outbox-cdc", 13, 2, "Transactional Outbox", Category::Messaging, "durability", "Atomic DB commit and event publication", {"acid", "idempotency", "messaging"}, {"wal", "commit-log"}},

        // Week 3: Caching (Days 15-20)
        {"resp-kv", 15, 3, "In-Memory KV Server", Category::Caching, "memory-cache", "Single-threaded event-loop KV engine", {"cache", "low-latency", "performance"}, {}},
        {"eviction-lru", 16, 3, "LRU/LFU Eviction", Category::Caching, "memory-cache", "Bounded memory eviction policy", {"cache", "memory", "isolation"}, {"resp-kv"}},
        {"rdb-aof", 17, 3, "RDB Snapshot & AOF", Category::Caching, "durability", "Hybrid snapshot + append-only persistence", {"durability", "recovery", "cache"}, {"wal", "resp-kv"}},
        {"redis-replica", 18, 3, "Leader-Follower Replication", Category::Caching, "replication", "Async stream replication with PSYNC offset", {"replication", "scale", "read-heavy"}, {"rdb-aof"}},
        {"sentinel-ha", 19, 3, "Sentinel Failover", Category::Caching, "consensus", "Health quorum and automatic primary promotion", {"ha", "failover", "consensus"}, {"redis-replica"}},
        {"cache-aside", 20, 3, "Cache-Aside & Pitfall Guard", Category::Caching, "memory-cache", "Singleflight/bloom/jitter against stampede", {"cache", "stability", "resilience"}, {"eviction-lru"}},

        // Week 4: Networking & RPC (Days 22-27)
        {"reactor-epoll", 22, 4, "Reactor Event Loop", Category::Runtime, "runtime-scheduling", "Non-blocking I/O multiplexing reactor", {"io", "low-latency", "throughput"}, {}},
        {"framed-rpc", 23, 4, "Length-Prefixed RPC Framing", Category::Messaging, "rpc-framing", "Sticky/partial packet framing codec", {"rpc", "network", "protocol"}, {"reactor-epoll"}},
        {"zero-copy", 24, 4, "Ring Buffer & Zero-Copy", Category::Runtime, "performance", "Reduced syscalls and allocation churn", {"performance", "throughput", "low-latency"}, {"reactor-epoll"}},
        {"load-balancer", 25, 4, "L7 Load Balancer", Category::Coordination, "sharding", "EWMA/P2C least-loaded request routing", {"routing", "scale", "resilience"}, {"framed-rpc"}},
        {"grpc-deadline", 26, 4, "Deadline Propagation", Category::Coordination, "flow-control", "Cancel-aware end-to-end RPC timeouts", {"timeout", "stability", "rpc"}, {"framed-rpc"}},
        {"http2-mux", 27, 4, "Multiplexed Streams", Category::Messaging, "rpc-framing", "Single-connection concurrent stream mux", {"rpc", "low-latency", "flow-control"}, {"framed-rpc"}},

        // Week 5: Coordination (Days 29-34)
        {"raft-core", 29, 5, "Raft Election & Replication", Category::Coordination, "consensus", "Quorum leader election and log replication", {"consensus", "consistency", "ha"}, {"wal"}},
        {"raft-snapshot", 30, 5, "Raft ReadIndex & Snapshot", Category::Coordination, "consensus", "Linearizable reads and log compaction", {"consensus", "consistency", "durability"}, {"raft-core"}},
        {"zab-watch", 31, 5, "ZAB Watches & Ephemeral Nodes", Category::Coordination, "consensus", "Session-tied ephemeral znodes and watches", {"coordination", "consistency", "discovery"}, {"raft-core"}},
        {"service-discovery", 32, 5, "Service Discovery & Health", Category::Coordination, "discovery", "Lease registry with outlier ejection", {"discovery", "ha", "routing"}, {"zab-watch"}},
        {"rate-limiting", 33, 5, "Token/Leaky Bucket Limiter", Category::Coordination, "flow-control", "Quota enforcement per route or client", {"rate-limit", "stability", "tenant"}, {"backpressure-pull"}},
        {"resilience-patterns", 34, 5, "Circuit Breaker & Bulkhead", Category::Coordination, "reliability", "Fail-fast isolation and hedged retry", {"resilience", "retry", "isolation"}, {"grpc-deadline", "rate-limiting"}},

        // Week 6: Runtime & Scheduling (Days 36-41)
        {"go-gmp", 36, 6, "Work-Stealing GMP Scheduler", Category::Runtime, "runtime-scheduling", "M:N goroutine scheduler with stealing", {"runtime", "concurrency", "throughput"}, {"reactor-epoll"}},
        {"tokio-runtime", 37, 6, "Async Cooperative Runtime", Category::Runtime, "runtime-scheduling", "Poll-based tasks with timer/io drivers", {"runtime", "async", "low-latency"}, {"reactor-epoll"}},
        {"k8s-scheduler", 38, 6, "Filter-Score Scheduler", Category::Runtime, "scheduling", "Constraint filtering and spread scoring", {"scheduling", "multi-tenant", "scale"}, {}},
        {"cron-misfire", 39, 6, "Cron & Misfire Policies", Category::Runtime, "scheduling", "Idempotent scheduled jobs with catchup rules", {"scheduler", "idempotency", "reliability"}, {"delivery-semantics"}},
        {"distributed-lock", 40, 6, "Lease & Fencing Token", Category::Coordination, "consensus", "Monotonic fencing guards against split-brain", {"lock", "consistency", "safety"}, {"raft-core"}},
        {"connection-pool", 41, 6, "Bounded Connection Pool", Category::Runtime, "flow-control", "Health-checked pool with wait timeouts", {"pool", "stability", "performance"}, {"grpc-deadline"}},

        // Week 7: Observability & Extensibility (Days 43-48)
        {"structured-logging", 43, 7, "Structured JSON Logging", Category::Observability, "observability", "PII-redacted correlated structured logs", {"logging", "observability", "security"}, {}},
        {"prometheus-metrics", 44, 7, "RED Metrics & Histograms", Category::Observability, "observability", "Rate/Errors/Duration with bounded cardinality", {"metrics", "observability", "slo"}, {}},
        {"otel-tracing", 45, 7, "Distributed Tracing", Category::Observability, "observability", "W3C traceparent propagation and tail sampling", {"tracing", "observability", "latency"}, {"structured-logging"}},
        {"backpressure-overload", 46, 7, "Adaptive Overload Shedding", Category::Observability, "flow-control", "CoDel/AIMD concurrency limits with priority shed", {"backpressure", "overload", "stability"}, {"prometheus-metrics", "rate-limiting"}},
        {"graceful-shutdown", 47, 7, "Graceful Drain & LIFO Hooks", Category::Observability, "reliability", "Readiness flip, drain deadline, ordered teardown", {"shutdown", "ha", "reliability"}, {"prometheus-metrics"}},
        {"plugin-architecture", 48, 7, "Fault-Isolated Plugin Chain", Category::Observability, "extensibility", "Composable middleware with fail-open/closed", {"plugins", "extensibility", "isolation"}, {"structured-logging"}},

        // Week 8: Architecture & Capstone (Days 50-55)
        {"config-center", 50, 8, "Config Center & Canary", Category::Architecture, "config-control", "Long-poll, canary rollout, LKG disk fallback", {"config", "canary", "rollback"}, {"raft-core", "graceful-shutdown"}},
        {"deterministic-sim", 51, 8, "Deterministic Simulation", Category::Architecture, "verification", "Seeded event loop, failpoints, linearizability", {"testing", "safety", "consistency"}, {"raft-core"}},
        {"perf-engineering", 52, 8, "Performance Engineering", Category::Architecture, "performance", "HDR histogram, open-loop load, USE, M/M/1", {"performance", "latency", "capacity"}, {"prometheus-metrics"}},
        {"sharding-rebalance", 53, 8, "Sharding & Online Rebalance", Category::Architecture, "sharding", "Consistent hashing, slots, hot-key salting", {"sharding", "scale", "throughput"}, {"consumer-group"}},
        {"multi-tenant-isolation", 54, 8, "Multi-Tenant Isolation", Category::Architecture, "isolation", "DRR fair queue, cgroup limits, elastic borrow", {"multi-tenant", "isolation", "fairness"}, {"rate-limiting", "backpressure-overload"}},
        {"mini-infra-toolkit", 55, 8, "Mini Infra Toolkit", Category::Architecture, "extensibility", "Unified executor, timers, config, observability", {"toolkit", "lifecycle", "observability"}, {"config-center", "otel-tracing", "graceful-shutdown"}},
    };

    for (std::size_t i = 0; i < cards_.size(); ++i) {
        index_[cards_[i].id] = i;
    }
}

const PatternCard* PatternCatalog::find(const std::string& id) const {
    auto it = index_.find(id);
    if (it == index_.end()) {
        return nullptr;
    }
    return &cards_[it->second];
}

std::vector<const PatternCard*> PatternCatalog::search_by_tag(const std::string& tag) const {
    std::vector<const PatternCard*> out;
    for (const auto& card : cards_) {
        if (std::find(card.tags.begin(), card.tags.end(), tag) != card.tags.end()) {
            out.push_back(&card);
        }
    }
    return out;
}

std::vector<const PatternCard*> PatternCatalog::search_by_category(Category category) const {
    std::vector<const PatternCard*> out;
    for (const auto& card : cards_) {
        if (card.category == category) {
            out.push_back(&card);
        }
    }
    return out;
}

std::vector<const PatternCard*> PatternCatalog::search_by_week(int week) const {
    std::vector<const PatternCard*> out;
    for (const auto& card : cards_) {
        if (card.week == week) {
            out.push_back(&card);
        }
    }
    return out;
}

std::map<std::string, std::vector<std::string>> PatternCatalog::canonical_families() const {
    std::map<std::string, std::vector<std::string>> families;
    for (const auto& card : cards_) {
        families[card.family].push_back(card.id);
    }
    return families;
}

}  // namespace archdesign
