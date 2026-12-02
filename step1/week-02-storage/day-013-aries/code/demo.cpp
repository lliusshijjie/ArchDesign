#include "tests/test_support.hpp"
#include "src/aries.hpp"

#include <iostream>

namespace archdesign::test {

namespace {

void print_report(const RecoveryReport& report) {
    std::cout << "  checkpoint   = " << report.checkpoint_lsn << '\n'
              << "  redo window  = " << report.redo_start_lsn << " .. " << report.redo_end_lsn
              << '\n'
              << "  analysis     = " << report.analysis_records << " records\n"
              << "  redo         = " << report.redo_applied << " applied, "
              << report.redo_skipped << " skipped\n"
              << "  undo         = " << report.undo_actions << " actions, "
              << report.clrs_written << " CLRs, incomplete="
              << (report.undo_incomplete ? "yes" : "no") << '\n';

    std::cout << "  losers       = ";
    if (report.losers.empty()) {
        std::cout << "(none)\n";
    } else {
        for (std::size_t index = 0; index < report.losers.size(); ++index) {
            std::cout << (index == 0 ? "tx" : ", tx") << report.losers[index];
        }
        std::cout << '\n';
    }
}

}  // namespace

int run_trace() {
    std::cout << "== 1. 正常运行：两个事务交错，缓冲池只有 1 帧（强制 steal）==\n";
    AriesEngine db(1);

    const auto a = db.begin();
    db.update(a, 1, 0, 111);
    const auto b = db.begin();
    db.update(b, 2, 0, 222);
    db.update(b, 1, 1, 333);
    db.flush_log_tail();

    std::cout << db.dump_log();
    std::cout << "flushedLSN = " << db.flushed_lsn() << '\n';
    std::cout << db.dump_disk();

    std::cout << "\n== 2. 掉电：脏页和未 fsync 的日志尾部一起消失 ==\n";
    db.crash();

    std::cout << "\n== 3. 恢复 ==\n";
    const auto report = db.recover();
    print_report(report);

    std::cout << "\n恢复后的日志（多了 CLR 和 ABORT）：\n" << db.dump_log();
    std::cout << "恢复后的磁盘：\n" << db.dump_disk();
    return 0;
}

}  // namespace archdesign::test
