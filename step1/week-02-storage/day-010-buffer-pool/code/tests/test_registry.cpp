#include "test_support.hpp"

namespace archdesign::test {

void test_load_modify_evict_reload();
void test_hit_promotes_and_evicts_old();
void test_pin_blocks_eviction();
void test_scan_resistance();
void test_flush_all();

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> tests = {
        {"load_modify_evict_reload", test_load_modify_evict_reload},
        {"hit_promotes_and_evicts_old", test_hit_promotes_and_evicts_old},
        {"pin_blocks_eviction", test_pin_blocks_eviction},
        {"scan_resistance", test_scan_resistance},
        {"flush_all", test_flush_all},
    };
    return tests;
}

}  // namespace archdesign::test
