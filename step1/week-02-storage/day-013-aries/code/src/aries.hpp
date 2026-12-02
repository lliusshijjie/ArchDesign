// aries.hpp
//
// Day 13 的最小 ARIES 实现：Analysis / Redo / Undo 三阶段恢复，
// 物理日志 + pageLSN + recLSN + flushedLSN，CLR（补偿日志），模糊检查点。
//
// 这是教学实现，不是生产实现。刻意做的简化：
//   - 单线程，没有 latch / 锁管理器（靠“严格两阶段锁”的假设保证 undo 安全）；
//   - 页 = 8 个 64 位定长槽，日志里记的是槽的新旧值，不是任意字节；
//   - LSN 是日志记录的序号，不是字节偏移；
//   - 日志只增不截断；崩溃只丢“未 fsync 的尾部”，不模拟坏校验和/半条记录；
//   - 检查点写成一条记录（论文里是 begin_checkpoint + end_checkpoint）；
//   - 没有嵌套顶层动作（SMO）、没有 2PC、没有日志归档。
//
// 这些简化都在文章的“生产化缺口”里列出来了。

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace archdesign {

// 日志序号。0 表示“没有”。
using Lsn = std::uint64_t;
using TxId = std::uint32_t;
using PageId = std::uint32_t;
using SlotId = std::uint32_t;

inline constexpr Lsn kNoLsn = 0;
inline constexpr PageId kNoPage = 0;
inline constexpr std::size_t kPageSlots = 8;
inline constexpr std::size_t kUnlimitedUndo = std::numeric_limits<std::size_t>::max();

enum class LogType : std::uint8_t {
    Begin,       // 事务开始（undo 链的头）
    Update,      // 物理更新：page/slot 的 before -> after
    Commit,      // 提交
    Abort,       // 事务结束（正常回滚完成，或恢复期撤销完成）
    Clr,         // 补偿日志：一条“撤销动作”的 redo-only 记录
    Checkpoint,  // 模糊检查点：携带 DPT + 活跃事务表
};

enum class LogForce {
    Yes,  // 等日志落盘（提交必须用这个）
    No,   // 不等 fsync（用来演示“提交没落盘 = 没提交”）
};

const char* to_string(LogType type);

// 一个数据页。page_lsn = 最后一次修改这个页的日志记录的 LSN（InnoDB 的 FIL_PAGE_LSN）。
struct Page {
    std::array<std::uint64_t, kPageSlots> slots{};
    Lsn page_lsn = kNoLsn;
};

// 一条日志记录。真实系统里 after/before 是任意字节；这里用 64 位值代替。
struct LogRecord {
    Lsn lsn = kNoLsn;
    Lsn prev_lsn = kNoLsn;  // 同一事务的上一条日志，构成 undo 链
    TxId txid = 0;
    LogType type = LogType::Begin;

    PageId page = kNoPage;
    SlotId slot = 0;
    std::uint64_t before = 0;  // 旧值：undo 时写回
    std::uint64_t after = 0;   // 新值：redo 时写入

    // 仅 CLR 使用：这条 CLR 撤掉之后，undo 游标该跳到哪里。
    Lsn undo_next_lsn = kNoLsn;

    // 仅 Checkpoint 使用。
    std::map<PageId, Lsn> dirty_page_table;  // page -> recLSN
    std::map<TxId, Lsn> active_table;        // tx -> lastLSN
};

// 一次恢复的可观测结果。测试和文章里的数字都来自这里。
struct RecoveryReport {
    Lsn checkpoint_lsn = kNoLsn;    // 本次恢复用的检查点
    Lsn redo_start_lsn = kNoLsn;    // redo 起点 = min(recLSN)
    Lsn redo_end_lsn = kNoLsn;      // 日志末尾
    std::size_t analysis_records = 0;
    std::size_t redo_applied = 0;   // 真正重放的页更新数
    std::size_t redo_skipped = 0;   // 因为 pageLSN 已经更新而跳过的
    std::size_t undo_actions = 0;   // 撤销了几个 Update
    std::size_t clrs_written = 0;   // 写了几条 CLR
    bool undo_incomplete = false;   // 预算用完，undo 没做完
    std::vector<TxId> losers;       // 需要回滚的事务
    std::map<PageId, Lsn> dirty_pages;  // 分析阶段结束时的 DPT
};

class AriesEngine {
public:
    explicit AriesEngine(std::size_t frames = 4);

    // ---- 正常运行路径 ----
    TxId begin();
    void update(TxId tx, PageId page, SlotId slot, std::uint64_t value);
    void commit(TxId tx, LogForce force = LogForce::Yes);
    std::size_t abort(TxId tx);  // 正常回滚，返回写了多少条 CLR
    void checkpoint();           // 模糊检查点：只刷日志，不刷数据页
    void flush_page(PageId page);  // 遵守 WAL：先刷日志到 pageLSN，再写页
    void flush_all_pages();
    void flush_log_tail();       // 后台日志写线程把日志刷到末尾

    // ---- 故障与恢复 ----
    void crash();  // 丢掉缓冲池里的脏页 + 丢掉未 fsync 的日志尾部
    RecoveryReport recover(std::size_t max_undo_actions = kUnlimitedUndo);

    // ---- 观测 ----
    std::uint64_t read_slot(PageId page, SlotId slot);
    Lsn read_page_lsn(PageId page);  // 缓冲池里那份页的 pageLSN
    std::uint64_t disk_value(PageId page, SlotId slot) const;
    Lsn disk_page_lsn(PageId page) const;
    Lsn flushed_lsn() const { return durable_hw_; }
    Lsn last_lsn() const;
    Lsn last_checkpoint_lsn() const { return checkpoint_lsn_; }
    std::size_t log_records() const { return log_.size(); }
    std::size_t dirty_pages() const { return dirty_.size(); }
    std::size_t buffer_frames() const { return frames_.size(); }
    std::string dump_log() const;
    std::string dump_disk() const;

private:
    struct TxState {
        Lsn last_lsn = kNoLsn;
    };

    // 缓冲池
    Page& fetch(PageId page);
    void evict_if_needed();

    // 日志
    Lsn append(LogRecord record);
    void flush_log(Lsn upto);
    const LogRecord& log_at(Lsn lsn) const;

    // 撤销
    Lsn undo_one(const LogRecord& record, TxId tx);
    Lsn next_undo_target(Lsn cursor) const;  // 跳过 CLR/BEGIN，找到下一条 Update
    void write_end_record(TxId tx);

    std::size_t capacity_ = 4;

    std::map<PageId, Page> disk_;    // 磁盘上的页
    std::map<PageId, Page> frames_;  // 缓冲池里的页副本
    std::vector<PageId> order_;      // FIFO 驱逐顺序
    std::set<PageId> dirty_;         // 缓冲池里的脏页
    std::map<PageId, Lsn> rec_lsn_;  // 脏页第一次变脏的 LSN（DPT 的运行时版本）

    std::map<Lsn, LogRecord> log_;  // 内存日志（含未 fsync 的尾部）
    Lsn next_lsn_ = 1;              // LSN 单调递增，崩溃后不回退
    Lsn durable_hw_ = kNoLsn;       // flushedLSN：已经 fsync 到的最高 LSN

    std::map<TxId, TxState> active_;  // 活跃事务表
    TxId next_txid_ = 1;
    Lsn checkpoint_lsn_ = kNoLsn;  // 最近一次检查点
};

}  // namespace archdesign
