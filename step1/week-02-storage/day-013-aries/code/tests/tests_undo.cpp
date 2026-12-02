// tests_undo.cpp
//
// Day 13 的 ARIES 行为测试：redo、undo、steal、no-force、CLR 的可重启动、
// 检查点对 redo 起点的影响，以及“没 fsync 的提交不算提交”。
//

#include "test_support.hpp"
#include "aries.hpp"

namespace archdesign::test {

using archdesign::AriesEngine;

// 2. steal + no-force：未提交的脏页被驱逐写回磁盘，恢复时必须撤销。
void test_steal_writes_uncommitted_page_then_undo() {
    AriesEngine db(1);  // 只有一帧，必然发生驱逐

    const auto a = db.begin();
    db.update(a, 1, 0, 42);  // 未提交

    const auto b = db.begin();
    db.update(b, 2, 0, 7);  // 需要新帧 -> 页 1 被写回磁盘

    check(db.disk_value(1, 0) == 42, "steal: an uncommitted value must reach disk");
    check(db.dirty_pages() == 1, "only page 2 should still be dirty");

    db.flush_log_tail();
    db.crash();
    const auto report = db.recover();

    check(report.losers.size() == 2, "both open transactions are losers");
    check(report.undo_actions == 2, "one undo action per logged update");
    check(report.clrs_written == 2, "every undo action is logged as a CLR");
    check(db.read_slot(1, 0) == 0, "undo must restore the before-image");
    check(db.read_slot(2, 0) == 0, "undo must clear the second page too");
    check(db.disk_value(1, 0) == 0, "the durable state must be the undone state");
}

// 4. CLR 是 redo-only：回滚过的修改，崩溃后不能“复活”。
void test_aborted_change_does_not_resurrect() {
    AriesEngine db(4);

    const auto tx = db.begin();
    db.update(tx, 1, 0, 99);
    const auto clrs = db.abort(tx);

    check(clrs == 1, "abort must write one CLR");
    check(db.read_slot(1, 0) == 0, "abort must restore the before-image");

    db.crash();  // 脏页丢掉：CLR 的效果只能靠 redo 重放
    const auto report = db.recover();

    check(report.losers.empty(), "an aborted transaction is finished, not a loser");
    check(report.undo_actions == 0, "recovery must not undo it a second time");
    check(report.redo_applied == 2, "the update and its CLR are both replayed");
    check(db.read_slot(1, 0) == 0, "redo of the CLR must keep the rollback");
}

// 5. 恢复途中再崩：CLR 的 undoNextLSN 让第二次恢复从断点继续。
void test_crash_during_undo_resumes_with_clr() {
    AriesEngine db(4);

    const auto tx = db.begin();
    db.update(tx, 1, 0, 10);
    db.update(tx, 1, 1, 20);
    db.update(tx, 1, 0, 30);  // slot 0: 0 -> 10 -> 30
    db.flush_log_tail();
    db.crash();

    const auto first = db.recover(1);  // 只允许撤销一步
    check(first.undo_incomplete, "one step cannot roll back three updates");
    check(first.undo_actions == 1, "exactly one undo action");
    check(db.read_slot(1, 0) == 10, "the newest update is undone first");
    check(db.read_slot(1, 1) == 20, "older updates are still applied");

    db.crash();  // 恢复做着做着又崩了
    const auto second = db.recover();

    check(!second.undo_incomplete, "the resumed recovery must finish");
    check(second.undo_actions == 2, "the CLR tells recovery where to resume");
    check(second.redo_applied >= 1, "redo must replay the CLR it finds in the log");
    check(db.read_slot(1, 0) == 0, "slot 0 must be fully undone");
    check(db.read_slot(1, 1) == 0, "slot 1 must be fully undone");
}

}  // namespace archdesign::test
