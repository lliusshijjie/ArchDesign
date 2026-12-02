#include "aries.hpp"

#include <iterator>
#include <set>

namespace archdesign {

// ---- 恢复 ----

RecoveryReport AriesEngine::recover(std::size_t max_undo_actions) {
    RecoveryReport report;

    // ---------- 阶段 1：Analysis ----------
    // 目标：重建 DPT（脏页 -> recLSN）和 ATT（活跃事务 -> lastLSN），确定 redo 起点和 losers。
    std::map<PageId, Lsn> dpt;
    std::map<TxId, Lsn> att;

    auto cursor = log_.begin();
    if (checkpoint_lsn_ != kNoLsn) {
        const auto ckpt = log_.find(checkpoint_lsn_);
        if (ckpt == log_.end()) {
            checkpoint_lsn_ = kNoLsn;
        } else {
            dpt = ckpt->second.dirty_page_table;
            att = ckpt->second.active_table;
            report.checkpoint_lsn = checkpoint_lsn_;
            cursor = std::next(ckpt);  // 从检查点之后开始扫
        }
    }

    for (; cursor != log_.end(); ++cursor) {
        const LogRecord& record = cursor->second;
        ++report.analysis_records;

        switch (record.type) {
        case LogType::Update:
        case LogType::Clr:
            att[record.txid] = record.lsn;  // 最新的 undo 起点
            if (record.page != kNoPage) {
                // 只记第一次，也就是最小的 recLSN。
                dpt.emplace(record.page, record.lsn);
            }
            break;
        case LogType::Commit:
        case LogType::Abort:
            att.erase(record.txid);  // 已结束，不是 loser
            break;
        case LogType::Checkpoint:
            // 只从最新的检查点开始扫，正常不会遇到；遇到就以它为准。
            dpt = record.dirty_page_table;
            att = record.active_table;
            break;
        case LogType::Begin:
            att.emplace(record.txid, record.lsn);
            break;
        }
    }

    for (const auto& entry : att) {
        report.losers.push_back(entry.first);
    }

    // redo 起点 = 所有脏页里最小的 recLSN。这一步是 ARIES 的关键：
    // “从最后一次检查点开始重放”是错的，必须从最早的脏页开始。
    Lsn redo_start = kNoLsn;
    for (const auto& entry : dpt) {
        if (redo_start == kNoLsn || entry.second < redo_start) {
            redo_start = entry.second;
        }
    }
    if (redo_start == kNoLsn) {
        redo_start = last_lsn() + 1;  // 一个脏页都没有：没有东西要 redo
    }

    report.redo_start_lsn = redo_start;
    report.redo_end_lsn = last_lsn();
    report.dirty_pages = dpt;

    // ---------- 阶段 2：Redo ----------
    // 重复历史：所有更新都重放一遍，包括之后要回滚的事务（rolling back）。
    // 幂等性靠 pageLSN：页上已经 >= 这条日志的 LSN，就说明它（以及之前的）已经生效。
    rec_lsn_ = dpt;
    dirty_.clear();

    for (auto it = log_.lower_bound(redo_start); it != log_.end(); ++it) {
        const LogRecord& record = it->second;
        if (record.type != LogType::Update && record.type != LogType::Clr) {
            continue;
        }

        const auto rec = dpt.find(record.page);
        if (rec == dpt.end() || rec->second > record.lsn) {
            // 这个页在崩溃时是干净的（已经刷过），最多重放到 recLSN 就够。
            ++report.redo_skipped;
            continue;
        }

        Page& frame = fetch(record.page);
        if (frame.page_lsn >= record.lsn) {
            ++report.redo_skipped;
            continue;
        }

        frame.slots[record.slot] = record.after;
        frame.page_lsn = record.lsn;
        if (dirty_.insert(record.page).second) {
            rec_lsn_[record.page] = record.lsn;
        }
        ++report.redo_applied;
    }

    // ---------- 阶段 3：Undo ----------
    // 从所有 loser 里挑“最大 lastLSN”先撤，保证全局逆序。
    active_.clear();
    for (const auto& entry : att) {
        active_[entry.first] = TxState{entry.second};
    }

    std::map<Lsn, TxId> pending;  // undoNextLSN -> txid
    for (const auto& entry : att) {
        pending.emplace(entry.second, entry.first);
    }

    std::size_t budget = max_undo_actions;
    while (!pending.empty()) {
        auto pick = std::prev(pending.end());  // LSN 最大的那个 loser
        const TxId tx = pick->second;
        const Lsn target = next_undo_target(pick->first);

        if (target == kNoLsn) {
            pending.erase(pick);
            write_end_record(tx);  // 这个 loser 撤完了
            continue;
        }
        if (budget == 0) {
            report.undo_incomplete = true;
            break;
        }
        --budget;

        pending.erase(pick);
        const LogRecord copy = log_at(target);  // undo_one 会写新记录，先拷一份
        const Lsn clr_lsn = undo_one(copy, tx);
        ++report.undo_actions;
        ++report.clrs_written;
        pending.emplace(clr_lsn, tx);  // 下一轮从 CLR 的 undoNextLSN 继续
    }

    // 恢复结束：完整跑完时把恢复过的页写回，让磁盘终态自洽（真实系统是异步刷的）。
    // 没跑完（undo_incomplete）就不写页：等价于“页写入器还没来得及动手就又崩了”，
    // 这正是 CLR 存在的理由——页上还没有撤销效果，下次恢复只能靠日志里的 CLR 重放出来。
    flush_log_tail();  // CLR 必须落盘，否则这次撤销就白做了

    if (!report.undo_incomplete) {
        flush_all_pages();
    }
    return report;
}

}  // namespace archdesign
