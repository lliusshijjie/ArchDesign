#include "test_support.hpp"

namespace archdesign::test {

void test_basic_and_reopen();
void test_wal_recovery_without_flush();
void test_partial_tail_is_truncated();
void test_checksum_corruption_truncates_tail();
void test_flush_and_compaction();
void test_tombstone_persistence();

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> tests = {
        {"basic_and_reopen", test_basic_and_reopen},
        {"wal_recovery_without_flush", test_wal_recovery_without_flush},
        {"partial_tail_is_truncated", test_partial_tail_is_truncated},
        {"checksum_corruption_truncates_tail", test_checksum_corruption_truncates_tail},
        {"flush_and_compaction", test_flush_and_compaction},
        {"tombstone_persistence", test_tombstone_persistence},
    };
    return tests;
}

}  // namespace archdesign::test
