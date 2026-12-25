// demo.cpp
//
// 演示窗口边界毛刺、令牌桶 vs 漏桶、批量租约降低 RPC、以及多租户隔离。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    std::cout << "== 1. 边界毛刺：FixedWindow vs SlidingWindowLog (limit=5, win=1s) ==\n";
    FixedWindowLimiter fw(5, 1000);
    SlidingWindowLogLimiter sw(5, 1000);
    int fw_ok = 0;
    int sw_ok = 0;
    for (int i = 0; i < 5; ++i) {
        fw_ok += fw.allow(950).allowed ? 1 : 0;
        sw_ok += sw.allow(950).allowed ? 1 : 0;
    }
    for (int i = 0; i < 5; ++i) {
        fw_ok += fw.allow(1050).allowed ? 1 : 0;
        sw_ok += sw.allow(1050).allowed ? 1 : 0;
    }
    std::cout << "  across boundary: FixedWindow=" << fw_ok << ", SlidingLog=" << sw_ok << "\n\n";

    std::cout << "== 2. 令牌桶（突发）vs 漏桶（平滑流出） ==\n";
    TokenBucketLimiter tb({3.0, 10.0});
    LeakyBucketLimiter lb({3.0, 10.0});
    std::cout << "  TokenBucket allow@0ms: ";
    for (int i = 0; i < 4; ++i) std::cout << tb.allow(0).allowed << " ";
    std::cout << "\n  LeakyBucket release@0ms: ";
    for (int i = 0; i < 3; ++i) std::cout << lb.allow(0).scheduled_at_ms << "ms ";
    std::cout << "\n\n";

    std::cout << "== 3. 批量租约减少中心 Redis RPC ==\n";
    CentralQuotaStore store;
    QuotaBatchConfig batch;
    batch.batch_size = 20.0;
    batch.lease_ttl_ms = 5000;
    DistributedQuotaClient client(store, "orders", {100.0, 100.0}, batch);
    int ok = 0;
    for (int i = 0; i < 100; ++i) ok += client.allow(0).allowed ? 1 : 0;
    std::cout << "  100 requests allowed=" << ok << ", central RPCs=" << store.rpc_count() << "\n";
}

}  // namespace archdesign::test
