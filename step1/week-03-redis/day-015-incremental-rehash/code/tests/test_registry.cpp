#include "test_support.hpp"

namespace archdesign::test {

void test_basic();
void test_growth();
void test_no_stall();
void test_lookup_both_tables();
void test_insert_new_table();
void test_erase_both_tables();
void test_shrink();
void test_time_budget();
void test_scan_stable();
void test_scan_during_rehash();
void test_model();

std::span<const TestCase> test_cases() {
    static constexpr TestCase cases[] = {
        {"basic", test_basic},
        {"growth", test_growth},
        {"no_stall", test_no_stall},
        {"lookup_both_tables", test_lookup_both_tables},
        {"insert_new_table", test_insert_new_table},
        {"erase_both_tables", test_erase_both_tables},
        {"shrink", test_shrink},
        {"time_budget", test_time_budget},
        {"scan_stable", test_scan_stable},
        {"scan_during_rehash", test_scan_during_rehash},
        {"model", test_model},
    };
    return cases;
}

}  // namespace archdesign::test
