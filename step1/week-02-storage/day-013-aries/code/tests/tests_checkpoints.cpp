// tests_checkpoints.cpp
//
// Day 13 的 ARIES 行为测试：redo、undo、steal、no-force、CLR 的可重启动、
// 检查点对 redo 起点的影响，以及“没 fsync 的提交不算提交”。
//

#include "test_support.hpp"
#include "aries.hpp"

namespace archdesign::test {

using archdesign::AriesEngine;
using archdesign::Lsn;

// 6a. 检查点时没有脏页：redo 可以从检查点之后开始。
void test_clean_checkpoint_advances_redo_start() {
    AriesEngine db(4);

    const auto a = db.begin();
    db.update(a, 1, 0, 11);
    db.commit(a);
    db.flush_all_pages();  // 页 1 干净了
    db.checkpoint();
    const Lsn checkpoint = db.last_checkpoint_lsn();

    const auto b = db.begin();
    db.update(b, 2, 0, 22);
    db.commit(b);
    db.crash();

    const auto report = db.recover();
    check(report.checkpoint_lsn == checkpoint, "recovery must use the checkpoint");
    check(report.redo_start_lsn > checkpoint, "clean checkpoint lets redo start after it");
    check(report.redo_applied == 1, "only the post-checkpoint update needs redo");
    check(db.read_slot(1, 0) == 11, "the pre-checkpoint page is already durable");
    check(db.read_slot(2, 0) == 22, "the post-checkpoint page is replayed");
}

// 6b. 检查点时还有脏页：redo 必须回到脏页的 recLSN，也就是检查点之前。
void test_dirty_checkpoint_keeps_redo_start_early() {
    AriesEngine db(4);

    const auto a = db.begin();
    db.update(a, 1, 0, 11);  // 脏页，未提交，也没刷
    db.checkpoint();
    const Lsn checkpoint = db.last_checkpoint_lsn();
    db.crash();

    const auto report = db.recover();
    check(report.redo_start_lsn < checkpoint, "a dirty page keeps redo before the checkpoint");
    check(report.losers.size() == 1, "the open transaction is a loser");
    check(db.read_slot(1, 0) == 0, "the uncommitted update is redone and then undone");
}

// 8. WAL：数据页落盘之前，日志必须已经落盘。
void test_wal_flushes_log_before_page() {
    AriesEngine db(4);

    const auto tx = db.begin();
    db.update(tx, 1, 0, 5);

    check(db.disk_page_lsn(1) == 0, "the page has not been written yet");
    check(db.flushed_lsn() < db.read_page_lsn(1), "the log is still behind the page");

    db.flush_page(1);

    check(db.disk_page_lsn(1) == db.read_page_lsn(1), "page and frame must agree");
    check(db.flushed_lsn() >= db.disk_page_lsn(1),
          "WAL: flushedLSN must be at least the page LSN before the page hits disk");
    check(db.disk_value(1, 0) == 5, "the page content is on disk");
}

}  // namespace archdesign::test
