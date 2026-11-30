// tests_cache.cpp
//
// LRU/TTL、Bloom、负缓存、击穿、雪崩、降级、一致性。

#include <atomic>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "test_support.hpp"

namespace archdesign::test {

void test_lru_eviction() {
    LruCache cache(2);
    cache.set("a", CacheEntry{"A", kEpoch + 1000, kEpoch + 1000, false});
    cache.set("b", CacheEntry{"B", kEpoch + 1000, kEpoch + 1000, false});
    check(cache.get("a", kEpoch).has_value(), "get a");
    cache.set("c", CacheEntry{"C", kEpoch + 1000, kEpoch + 1000, false});
    check(cache.size() == 2, "capacity is bounded");
    check(!cache.peek("b").has_value(), "least recently used entry evicted");
    check(cache.peek("a").has_value() && cache.peek("c").has_value(), "a/c remain");
}

void test_lru_ttl() {
    LruCache cache(2);
    cache.set("k", CacheEntry{"v", kEpoch + 10, kEpoch + 5, false});
    check(cache.get("k", kEpoch).has_value(), "fresh");
    check(cache.get("k", kEpoch + 6, true).has_value(), "include_expired returns stale");
    check(!cache.get("k", kEpoch + 11).has_value(), "hard expiry removes entry");
    check(cache.expired() == 1, "expired counter");
}

void test_bloom() {
    BloomFilter bloom(1024, 3);
    bloom.add("alpha");
    bloom.add("beta");
    check(bloom.might_contain("alpha"), "no false negative for alpha");
    check(bloom.might_contain("beta"), "no false negative for beta");
    for (int i = 0; i < 200; ++i) {
        if (!bloom.might_contain("missing-" + std::to_string(i))) continue;
        // 假阳性允许；这里只验证不会出现“加过却说不存在”。
    }
    check(bloom.added() == 2, "added count");
    check(bloom.bits() >= 1024, "bit count");
}

void test_cache_hit_miss() {
    Database db;
    db.set("k", "v");
    CacheConfig config;
    config.use_bloom = false;
    CacheAside cache(db, config);

    const auto first = cache.get("k", kEpoch);
    check(first.found && first.value == "v", "first load");
    const auto second = cache.get("k", kEpoch + 1);
    check(second.found && second.value == "v", "cache hit");
    check(db.gets() == 1, "DB queried once");
    check(cache.stats().hits == 1, "one cache hit");
}

void test_negative_cache() {
    Database db;
    CacheConfig config;
    config.use_bloom = false;
    CacheAside cache(db, config);

    check(!cache.get("missing", kEpoch).found, "first miss");
    check(db.gets() == 1, "one DB miss");
    check(!cache.get("missing", kEpoch + 10).found, "negative cache hit");
    check(db.gets() == 1, "negative cache prevents second DB query");
    check(cache.stats().negative_hits == 1, "negative hit counted");

    check(!cache.get("missing", kEpoch + 1000).found, "negative cache expired");
    check(db.gets() == 2, "after negative TTL the DB is queried again");
}

void test_penetration_bloom() {
    Database db;
    db.set("exists", "v");
    CacheConfig config;
    config.use_bloom = true;
    CacheAside cache(db, config);

    check(cache.get("exists", kEpoch).found, "existing key loads");
    check(!cache.get("missing", kEpoch).found, "missing key rejected by Bloom");
    check(db.gets() == 1, "Bloom prevents DB query for missing key");
    check(cache.stats().penetration_prevented >= 1, "penetration counter");
}

void test_singleflight() {
    Database db;
    db.set("hot", "value");
    db.set_latency_ms(50);
    CacheConfig config;
    config.use_bloom = false;
    CacheAside cache(db, config);

    std::atomic<int> found{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i) {
        threads.emplace_back([&] {
            const auto result = cache.get("hot", kEpoch);
            if (result.found && result.value == "value") ++found;
        });
    }
    for (auto& thread : threads) thread.join();

    check(found == 8, "all waiters get the value");
    check(db.gets() == 1, "singleflight collapses 8 concurrent misses into 1 DB query");
}

void test_stale_serve() {
    Database db;
    db.set("k", "v1");
    CacheConfig config;
    config.use_bloom = false;
    config.ttl_ms = 100;
    config.stale_window_ms = 500;
    config.serve_stale = true;
    CacheAside cache(db, config);

    check(cache.get("k", kEpoch).value == "v1", "load");
    const auto stale = cache.get("k", kEpoch + 150);
    check(stale.found && stale.stale && stale.value == "v1", "stale value served");
    check(db.gets() == 1, "stale serve does not hit DB");

    db.set("k", "v2");
    cache.refresh("k", kEpoch + 150);
    check(cache.get("k", kEpoch + 160).value == "v2", "refresh updates cache");
}

void test_avalanche_jitter() {
    Database db;
    for (int i = 0; i < 20; ++i) db.set("k" + std::to_string(i), "v");
    CacheConfig config;
    config.use_bloom = false;
    config.ttl_ms = 1000;
    config.jitter_ms = 500;
    config.seed = 7;
    CacheAside cache(db, config);

    std::set<i64> expiries;
    for (int i = 0; i < 20; ++i) {
        (void)cache.get("k" + std::to_string(i), kEpoch);
        const auto entry = cache.peek("k" + std::to_string(i));
        check(entry.has_value(), "entry cached");
        expiries.insert(entry->stale_at_ms);
    }
    check(expiries.size() > 1, "jitter spreads logical expiry");
    check(*expiries.rbegin() - *expiries.begin() <= 500, "jitter bounded");
}

void test_write_invalidate() {
    Database db;
    db.set("k", "old");
    CacheConfig config;
    config.use_bloom = false;
    CacheAside cache(db, config);

    check(cache.get("k", kEpoch).value == "old", "old cached");
    cache.set("k", "new", kEpoch);
    check(cache.get("k", kEpoch + 1).value == "new", "write invalidates and reloads");
    check(db.gets() == 2, "two reads: old load + after invalidation");
    check(cache.stats().writes == 1, "write counted");
}

void test_db_failure_stale() {
    Database db;
    db.set("k", "v");
    CacheConfig config;
    config.use_bloom = false;
    config.ttl_ms = 100;
    config.stale_window_ms = 1000;
    config.serve_stale = true;
    CacheAside cache(db, config);

    check(cache.get("k", kEpoch).found, "initial load");
    db.set_fail(true);
    const auto degraded = cache.get("k", kEpoch + 1200);
    check(degraded.found && degraded.degraded, "DB failure -> stale fallback");
    check(cache.stats().degraded == 1, "degraded counter");
}

void test_refresh_updates() {
    Database db;
    db.set("k", "v1");
    CacheConfig config;
    config.use_bloom = false;
    CacheAside cache(db, config);

    cache.refresh("k", kEpoch);
    check(cache.get("k", kEpoch + 1).value == "v1", "refresh populated cache");
    db.set("k", "v2");
    cache.refresh("k", kEpoch + 2);
    check(cache.get("k", kEpoch + 3).value == "v2", "refresh replaced value");
}

void test_stats() {
    Database db;
    db.set("hit", "v");
    CacheConfig config;
    config.use_bloom = false;
    CacheAside cache(db, config);

    (void)cache.get("hit", kEpoch);
    (void)cache.get("hit", kEpoch + 1);
    (void)cache.get("miss", kEpoch);
    const CacheStats stats = cache.stats();
    check(stats.hits == 1, "hit metric");
    check(stats.misses >= 1, "miss metric");
    check(stats.db_loads == 2, "db load metric");
}

void test_capacity() {
    Database db;
    for (const char* key : {"a", "b", "c"}) db.set(key, key);
    CacheConfig config;
    config.use_bloom = false;
    config.capacity = 2;
    CacheAside cache(db, config);

    (void)cache.get("a", kEpoch);
    (void)cache.get("b", kEpoch);
    (void)cache.get("c", kEpoch);
    check(cache.cache_size() == 2, "cache capacity");
    check(!cache.peek("a").has_value(), "oldest entry evicted");
}

}  // namespace archdesign::test
