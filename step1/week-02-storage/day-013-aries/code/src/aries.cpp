#include "aries.hpp"

#include <stdexcept>
#include <utility>

namespace archdesign {

AriesEngine::AriesEngine(std::size_t frames) : capacity_(frames == 0 ? 1 : frames) {}

std::uint64_t AriesEngine::read_slot(PageId page, SlotId slot) {
    if (slot >= kPageSlots) {
        throw std::out_of_range("slot out of range");
    }
    return fetch(page).slots[slot];
}

std::uint64_t AriesEngine::disk_value(PageId page, SlotId slot) const {
    if (slot >= kPageSlots) {
        throw std::out_of_range("slot out of range");
    }
    const auto it = disk_.find(page);
    return it == disk_.end() ? 0 : it->second.slots[slot];
}

Lsn AriesEngine::read_page_lsn(PageId page) {
    return fetch(page).page_lsn;
}

Lsn AriesEngine::disk_page_lsn(PageId page) const {
    const auto it = disk_.find(page);
    return it == disk_.end() ? kNoLsn : it->second.page_lsn;
}

Lsn AriesEngine::last_lsn() const {
    return log_.empty() ? kNoLsn : log_.rbegin()->first;
}

// ---- 正常路径 ----

TxId AriesEngine::begin() {
    const TxId tx = next_txid_++;
    LogRecord record;
    record.txid = tx;
    record.type = LogType::Begin;
    const Lsn lsn = append(std::move(record));
    active_[tx] = TxState{lsn};
    return tx;
}

void AriesEngine::update(TxId tx, PageId page, SlotId slot, std::uint64_t value) {
    const auto state = active_.find(tx);
    if (state == active_.end()) {
        throw std::logic_error("update: transaction " + std::to_string(tx) + " is not active");
    }
    if (slot >= kPageSlots) {
        throw std::out_of_range("slot out of range");
    }

    // 先把页读进来（可能触发驱逐，见 steal）。
    Page& frame = fetch(page);

    LogRecord record;
    record.prev_lsn = state->second.last_lsn;
    record.txid = tx;
    record.type = LogType::Update;
    record.page = page;
    record.slot = slot;
    record.before = frame.slots[slot];
    record.after = value;
    const Lsn lsn = append(std::move(record));

    frame.slots[slot] = value;
    frame.page_lsn = lsn;
    // 只有“第一次弄脏”才记 recLSN，而且必须取最小值，否则会漏 redo。
    if (dirty_.insert(page).second) {
        rec_lsn_[page] = lsn;
    }
    state->second.last_lsn = lsn;
}

void AriesEngine::commit(TxId tx, LogForce force) {
    const auto state = active_.find(tx);
    if (state == active_.end()) {
        throw std::logic_error("commit: transaction " + std::to_string(tx) + " is not active");
    }

    LogRecord record;
    record.prev_lsn = state->second.last_lsn;
    record.txid = tx;
    record.type = LogType::Commit;
    const Lsn lsn = append(std::move(record));

    // 提交点：日志必须先落盘，数据页不用（no-force）。
    if (force == LogForce::Yes) {
        flush_log(lsn);
    }
    active_.erase(tx);
}

Lsn AriesEngine::next_undo_target(Lsn cursor) const {
    while (cursor != kNoLsn) {
        const LogRecord& record = log_at(cursor);
        if (record.type == LogType::Clr) {
            cursor = record.undo_next_lsn;  // CLR 不能被 undo，只能跳过去
            continue;
        }
        if (record.type != LogType::Update) {
            cursor = record.prev_lsn;  // BEGIN / COMMIT / ABORT：沿链继续往前
            continue;
        }
        return cursor;
    }
    return kNoLsn;
}

Lsn AriesEngine::undo_one(const LogRecord& record, TxId tx) {
    const auto state = active_.find(tx);
    if (state == active_.end()) {
        throw std::logic_error("undo: transaction " + std::to_string(tx) + " is not active");
    }

    LogRecord clr;
    clr.prev_lsn = state->second.last_lsn;
    clr.txid = tx;
    clr.type = LogType::Clr;
    clr.page = record.page;
    clr.slot = record.slot;
    clr.before = record.after;   // 被撤销掉的值
    clr.after = record.before;   // 撤销之后页上应该是什么（redo 写这个）
    clr.undo_next_lsn = record.prev_lsn;  // 下次从哪继续 undo
    const Lsn lsn = append(std::move(clr));

    Page& frame = fetch(record.page);
    frame.slots[record.slot] = record.before;
    frame.page_lsn = lsn;
    if (dirty_.insert(record.page).second) {
        rec_lsn_[record.page] = lsn;
    }
    state->second.last_lsn = lsn;
    return lsn;
}

void AriesEngine::write_end_record(TxId tx) {
    LogRecord record;
    record.prev_lsn = active_[tx].last_lsn;
    record.txid = tx;
    record.type = LogType::Abort;
    append(std::move(record));
    active_.erase(tx);
}

std::size_t AriesEngine::abort(TxId tx) {
    if (active_.find(tx) == active_.end()) {
        throw std::logic_error("abort: transaction " + std::to_string(tx) + " is not active");
    }

    std::size_t clrs = 0;
    Lsn cursor = active_[tx].last_lsn;
    while ((cursor = next_undo_target(cursor)) != kNoLsn) {
        const LogRecord& target = log_at(cursor);
        const Lsn clr_lsn = undo_one(target, tx);
        (void)clr_lsn;
        ++clrs;
        cursor = target.prev_lsn;
    }

    // 回滚的“决定”也要落盘，否则崩溃后这条事务会被当成 loser 再撤一次（结果一样，但白做功）。
    write_end_record(tx);
    flush_log_tail();
    return clrs;
}

void AriesEngine::checkpoint() {
    LogRecord record;
    record.type = LogType::Checkpoint;
    record.dirty_page_table = rec_lsn_;  // 模糊：脏页还在内存里，不刷
    for (const auto& entry : active_) {
        record.active_table[entry.first] = entry.second.last_lsn;
    }
    const Lsn lsn = append(std::move(record));

    // 检查点记录本身要落盘，否则崩溃后“以为有这个检查点”是错的。
    flush_log(lsn);
    checkpoint_lsn_ = lsn;
}

// ---- 故障 ----

void AriesEngine::crash() {
    // 缓冲池里的脏页全丢；磁盘上只有之前写回的版本。
    frames_.clear();
    order_.clear();
    dirty_.clear();
    rec_lsn_.clear();
    active_.clear();  // 事务表在内存里，也丢

    // 日志只保留已 fsync 的部分；尾部丢掉。LSN 不回退（真实系统用 timeline 区分分叉）。
    for (auto it = log_.begin(); it != log_.end();) {
        if (it->first > durable_hw_) {
            it = log_.erase(it);
        } else {
            ++it;
        }
    }
    if (checkpoint_lsn_ > durable_hw_) {
        checkpoint_lsn_ = kNoLsn;  // 检查点记录本身丢了
    }
}

}  // namespace archdesign
