#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"lru_eviction", test_lru_eviction},
        {"lru_ttl", test_lru_ttl},
        {"bloom", test_bloom},
        {"cache_hit_miss", test_cache_hit_miss},
        {"negative_cache", test_negative_cache},
        {"penetration_bloom", test_penetration_bloom},
        {"singleflight", test_singleflight},
        {"stale_serve", test_stale_serve},
        {"avalanche_jitter", test_avalanche_jitter},
        {"write_invalidate", test_write_invalidate},
        {"db_failure_stale", test_db_failure_stale},
        {"refresh_updates", test_refresh_updates},
        {"stats", test_stats},
        {"capacity", test_capacity},
    };
    return cases;
}

}  // namespace archdesign::test
