#include "test_support.hpp"

namespace archdesign::test {

void test_basic_put_get_remove();
void test_wal_recovery();
void test_flush_and_compaction();
void test_overwrite_and_tombstone_persistence();

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> tests = {
        {"basic_put_get_remove", test_basic_put_get_remove},
        {"wal_recovery", test_wal_recovery},
        {"flush_and_compaction", test_flush_and_compaction},
        {"overwrite_and_tombstone_persistence", test_overwrite_and_tombstone_persistence},
    };
    return tests;
}

}  // namespace archdesign::test
