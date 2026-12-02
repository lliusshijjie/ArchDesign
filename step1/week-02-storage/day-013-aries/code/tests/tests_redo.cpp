// tests_redo.cpp
//
// Day 13 的 ARIES 行为测试：redo、undo、steal、no-force、CLR 的可重启动、
// 检查点对 redo 起点的影响，以及“没 fsync 的提交不算提交”。
//

#include "test_support.hpp"
#include "aries.hpp"

namespace archdesign::test {

using archdesign::AriesEngine;
using archdesign::LogForce;

// 1. no-force：提交只要求日志落盘，数据页还脏；崩溃后必须靠 redo 重放。
void test_redo_replays_committed_updates() {
    AriesEngine db(4);

    const auto tx = db.begin();
    db.update(tx, 1, 0, 100);
    db.update(tx, 1, 1, 200);
    db.commit(tx);

    check(db.dirty_pages() == 1, "commit must not force the dirty page out");
    check(db.disk_page_lsn(1) == 0, "the page must still be absent from disk");

    db.crash();
    const auto report = db.recover();

    check(db.read_slot(1, 0) == 100, "redo must restore slot 0");
    check(db.read_slot(1, 1) == 200, "redo must restore slot 1");
    check(report.redo_applied == 2, "both updates must be redone");
    check(report.undo_actions == 0, "a committed transaction is never undone");
    check(report.losers.empty(), "a committed transaction is not a loser");
}

// 3. 幂等：恢复跑两遍，第二遍什么都不该改。
void test_redo_is_idempotent() {
    AriesEngine db(4);

    const auto tx = db.begin();
    db.update(tx, 1, 0, 5);
    db.commit(tx);
    db.crash();

    const auto first = db.recover();
    check(first.redo_applied == 1, "first recovery must replay the update");
    check(db.read_slot(1, 0) == 5, "value after the first recovery");

    const auto second = db.recover();
    check(second.redo_applied == 0, "second recovery must skip everything via pageLSN");
    check(second.redo_skipped >= 1, "the update must be skipped, not applied");
    check(second.undo_actions == 0, "there is nothing left to undo");
    check(db.read_slot(1, 0) == 5, "idempotent recovery must not change the value");
}

// 7. 没 fsync 的提交不是提交：数据页已经在磁盘上，事务照样被回滚。
void test_unflushed_commit_is_lost() {
    AriesEngine db(4);

    const auto tx = db.begin();
    db.update(tx, 1, 0, 77);
    db.flush_page(1);  // 数据页先落盘了（WAL 保证日志也落到了这条更新）

    check(db.disk_value(1, 0) == 77, "the stolen page already carries the value");

    db.commit(tx, LogForce::No);  // 提交记录没等 fsync
    db.crash();                   // 掉电：提交记录丢了

    const auto report = db.recover();
    check(report.losers.size() == 1, "without a durable commit record the tx is a loser");
    check(report.undo_actions == 1, "its update must be undone");
    check(db.read_slot(1, 0) == 0, "an unflushed commit must not survive");
    check(db.disk_value(1, 0) == 0, "the durable value must be rolled back");
}

}  // namespace archdesign::test
