// demo.cpp
//
// 五个坑的现场演示：穿透、击穿、雪崩、降级、一致性。

#include <iostream>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    std::cout << "== 1. 穿透：Bloom + 负缓存 ==\n";
    Database db;
    db.set("user:1", "Alice");
    CacheConfig c1;
    c1.use_bloom = true;
    CacheAside cache1(db, c1);
    for (int i = 0; i < 100; ++i) (void)cache1.get("user:404-" + std::to_string(i), kEpoch);
    std::cout << "  100 次不存在的 key 查询，DB gets=" << db.gets()
              << "，penetration_prevented=" << cache1.stats().penetration_prevented << "\n\n";

    std::cout << "== 2. 击穿：singleflight ==\n";
    Database slow;
    slow.set("hot", "value");
    slow.set_latency_ms(50);
    CacheConfig c2;
    c2.use_bloom = false;
    CacheAside cache2(slow, c2);
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i) {
        threads.emplace_back([&] { (void)cache2.get("hot", kEpoch); });
    }
    for (auto& thread : threads) thread.join();
    std::cout << "  8 个并发 miss，DB gets=" << slow.gets()
              << "（没有单飞会是 8）\n\n";

    std::cout << "== 3. 雪崩：TTL jitter ==\n";
    Database many;
    for (int i = 0; i < 20; ++i) many.set("k" + std::to_string(i), "v");
    CacheConfig c3;
    c3.use_bloom = false;
    c3.ttl_ms = 1000;
    c3.jitter_ms = 500;
    CacheAside cache3(many, c3);
    std::set<i64> expiries;
    for (int i = 0; i < 20; ++i) {
        (void)cache3.get("k" + std::to_string(i), kEpoch);
        expiries.insert(cache3.peek("k" + std::to_string(i))->stale_at_ms);
    }
    std::cout << "  20 个 key 的逻辑过期时间有 " << expiries.size()
              << " 种（jitter 0 时会同时过期）\n\n";

    std::cout << "== 4. 降级：DB 挂了返回 stale ==\n";
    Database dying;
    dying.set("k", "v1");
    CacheConfig c4;
    c4.use_bloom = false;
    c4.ttl_ms = 100;
    c4.stale_window_ms = 1000;
    c4.serve_stale = true;
    CacheAside cache4(dying, c4);
    (void)cache4.get("k", kEpoch);
    dying.set_fail(true);
    const auto e = cache4.get("k", kEpoch + 1200);
    std::cout << "  found=" << e.found << " degraded=" << e.degraded << " value=" << e.value
              << "\n\n";

    std::cout << "== 5. 一致性：写后删缓存 ==\n";
    Database consistent;
    consistent.set("k", "old");
    CacheConfig c5;
    c5.use_bloom = false;
    CacheAside cache5(consistent, c5);
    std::cout << "  before=" << cache5.get("k", kEpoch).value;
    cache5.set("k", "new", kEpoch);
    std::cout << " after=" << cache5.get("k", kEpoch + 1).value
              << "（cache-aside：先更新 DB，再删 cache）\n";
}

}  // namespace archdesign::test
