#include "test_support.hpp"

namespace archdesign::test {

void test_redo_replays_committed_updates();
void test_steal_writes_uncommitted_page_then_undo();
void test_redo_is_idempotent();
void test_aborted_change_does_not_resurrect();
void test_crash_during_undo_resumes_with_clr();
void test_clean_checkpoint_advances_redo_start();
void test_dirty_checkpoint_keeps_redo_start_early();
void test_unflushed_commit_is_lost();
void test_wal_flushes_log_before_page();

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> tests = {
        {"redo_replays_committed_updates", test_redo_replays_committed_updates},
        {"steal_writes_uncommitted_page_then_undo", test_steal_writes_uncommitted_page_then_undo},
        {"redo_is_idempotent", test_redo_is_idempotent},
        {"aborted_change_does_not_resurrect", test_aborted_change_does_not_resurrect},
        {"crash_during_undo_resumes_with_clr", test_crash_during_undo_resumes_with_clr},
        {"clean_checkpoint_advances_redo_start", test_clean_checkpoint_advances_redo_start},
        {"dirty_checkpoint_keeps_redo_start_early", test_dirty_checkpoint_keeps_redo_start_early},
        {"unflushed_commit_is_lost", test_unflushed_commit_is_lost},
        {"wal_flushes_log_before_page", test_wal_flushes_log_before_page},
    };
    return tests;
}

}  // namespace archdesign::test
