#include "test_support.hpp"

namespace archdesign::test {

void test_snapshot_isolation();
void test_own_write_and_rollback();
void test_aborted_update_restores_old_value();
void test_delete_visibility();
void test_write_conflict();
void test_purge_horizon();

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> tests = {
        {"snapshot_isolation", test_snapshot_isolation},
        {"own_write_and_rollback", test_own_write_and_rollback},
        {"aborted_update_restores_old_value", test_aborted_update_restores_old_value},
        {"delete_visibility", test_delete_visibility},
        {"write_conflict", test_write_conflict},
        {"purge_horizon", test_purge_horizon},
    };
    return tests;
}

}  // namespace archdesign::test
