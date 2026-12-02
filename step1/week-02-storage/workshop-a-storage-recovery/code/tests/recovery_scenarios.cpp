#include "recovery_scenarios.hpp"

#include <array>
#include <string_view>
#include <utility>

namespace arch::test {

std::vector<Spec> build_scenarios() {
    std::vector<Spec> specs;
    const auto add = [&specs](std::string group, std::string id, std::string name) -> Spec& {
        Spec spec;
        spec.group = std::move(group);
        spec.id = std::move(id);
        spec.name = std::move(name);
        specs.push_back(std::move(spec));
        return specs.back();
    };

    // ---- A. 基线：正常关闭 vs 断电 --------------------------------
    {
        auto& spec = add("A. 基线", "B00-clean-reopen", "正常关闭后重开");
        spec.workload = Workload{120, 24, 7};
        spec.options.memtable_limit = 512;
        spec.options.compaction_trigger = 3;
        spec.close_cleanly = true;
        spec.note = "对照组：所有写入都确认并且正常关闭，重开后一条不少";
    }
    {
        auto& spec = add("A. 基线", "B01-nofsync-power-loss", "WAL 不 fsync 时断电");
        spec.workload = Workload{100, 32, 0};
        spec.options.memtable_limit = 1u << 20;
        spec.options.fsync_wal = false;
        spec.power_loss_at_end = true;
        spec.strict = false;
        spec.min_lost = 100;
        spec.note = "预期：确认过的 100 条写入全部丢失（没有 fsync 就没有持久化）";
    }
    {
        auto& spec = add("A. 基线", "B02-fsync-power-loss", "WAL 每条 fsync 时断电");
        spec.workload = Workload{100, 32, 0};
        spec.options.memtable_limit = 1u << 20;
        spec.power_loss_at_end = true;
        spec.min_lost = 0;
        spec.note = "预期：0 丢失（put 返回前已经 fsync）";
    }
    {
        auto& spec = add("A. 基线", "B03-group-commit-8", "group commit=8 的丢失窗口");
        spec.workload = Workload{100, 32, 0};
        spec.options.memtable_limit = 1u << 20;
        spec.options.group_commit = 8;
        spec.power_loss_at_end = true;
        spec.strict = false;
        spec.min_lost = 1;
        spec.max_lost = 7;
        spec.note = "预期：丢 1–7 条，等于最后一个 fsync 之后的窗口";
    }

    // ---- B. WAL 崩溃点位：每个点位 × 第 1/5/37 次 ----------------
    const std::array<std::string_view, 4> wal_points = {
        kWalBeforeAppend, kWalAfterAppend, kWalAfterDurability, kWalAfterMemtable};
    const std::array<int, 3> wal_occurrences = {1, 5, 37};
    for (const auto point : wal_points) {
        for (const int occurrence : wal_occurrences) {
            auto& spec = add("B. WAL 崩溃点位",
                             "W-" + std::string(point) + "@" + std::to_string(occurrence),
                             "WAL 写路径崩溃");
            spec.workload = Workload{120, 24, 7};
            spec.options.memtable_limit = 512;
            spec.options.compaction_trigger = 3;
            spec.crash_point = std::string(point);
            spec.occurrence = occurrence;
            spec.note = "严格：确认过的写入必须一条不少";
        }
    }

    // ---- C. flush 崩溃点位：第 1/2 次 flush ----------------------
    const std::array<std::string_view, 6> flush_points = {
        kFlushSstBeforeRename,        kFlushSstAfterRename,
        kFlushManifestBeforeCommit,   kFlushManifestAfterCommit,
        kFlushWalBeforeTruncate,      kFlushWalAfterTruncate};
    const std::array<int, 2> flush_occurrences = {1, 2};
    for (const auto point : flush_points) {
        for (const int occurrence : flush_occurrences) {
            auto& spec = add("C. flush 崩溃点位",
                             "F-" + std::string(point) + "@" + std::to_string(occurrence),
                             "flush 顺序边界崩溃");
            spec.workload = Workload{200, 24, 5};
            spec.options.memtable_limit = 384;
            spec.options.compaction_trigger = 4;
            spec.crash_point = std::string(point);
            spec.occurrence = occurrence;
            if (point == kFlushManifestAfterCommit && occurrence == 1) {
                spec.min_replayed = 1;
                spec.note = "manifest 已提交但 WAL 未截断：重放重复记录，靠幂等覆盖";
            } else {
                spec.note = "严格：SST/manifest 落盘后才允许截断 WAL";
            }
        }
    }

    // ---- D. compaction 崩溃点位 --------------------------------
    const std::array<std::string_view, 4> compact_points = {
        kCompactSstBeforeRename, kCompactSstAfterRename,
        kCompactManifestAfterCommit, kCompactOldDeleted};
    const std::array<int, 2> compact_occurrences = {1, 2};
    for (const auto point : compact_points) {
        for (const int occurrence : compact_occurrences) {
            auto& spec = add("D. compaction 崩溃点位",
                             "C-" + std::string(point) + "@" + std::to_string(occurrence),
                             "compaction 顺序边界崩溃");
            spec.workload = Workload{260, 24, 9};
            spec.options.memtable_limit = 320;
            spec.options.compaction_trigger = 3;
            spec.crash_point = std::string(point);
            spec.occurrence = occurrence;
            spec.note = "严格：新 SST 与 manifest 一起提交，孤儿文件启动时清理";
        }
    }

    // ---- E. WAL / SST 尾部破损 ---------------------------------
    {
        auto& spec = add("E. 尾部破损", "D01-torn-header", "WAL 尾部只有半条记录头");
        spec.workload = Workload{60, 24, 0};
        spec.options.memtable_limit = 1u << 20;
        spec.damage = Damage::TornHeader;
        spec.min_truncated = 13;
        spec.note = "预期：截断 13 字节，前 60 条记录全部保留";
    }
    {
        auto& spec = add("E. 尾部破损", "D02-garbage-tail", "WAL 尾部是垃圾字节");
        spec.workload = Workload{60, 24, 0};
        spec.options.memtable_limit = 1u << 20;
        spec.damage = Damage::GarbageTail;
        spec.min_truncated = 5;
        spec.note = "预期：截断 5 字节，然后还能继续追加";
    }
    {
        auto& spec = add("E. 尾部破损", "D03-midfile-flip", "WAL 中间一个字节翻转");
        spec.workload = Workload{60, 24, 0};
        spec.options.memtable_limit = 1u << 20;
        spec.damage = Damage::MidFileFlip;
        spec.strict = false;
        spec.min_truncated = 1;
        spec.min_lost = 1;
        spec.note = "预期：从损坏记录起截断，后面的确认写入丢失（保守但正确）";
    }
    {
        auto& spec = add("E. 尾部破损", "D04-sst-corrupt", "已落盘 SST 损坏");
        spec.workload = Workload{120, 24, 3};
        spec.options.memtable_limit = 512;
        spec.options.compaction_trigger = 3;
        spec.close_cleanly = true;
        spec.damage = Damage::SstFlip;
        spec.expect_corruption = true;
        spec.verify_continuation = false;
        spec.min_lost = 0;
        spec.strict = false;
        spec.note = "预期：检测到 CRC 不匹配并拒绝启动，而不是返回错误数据";
    }

    // ---- F. 错误顺序 / 缺 fsync 的配置 -------------------------
    {
        auto& spec = add("F. 错误配置", "X01-wal-cut-before-sst-durable",
                         "SST 没落盘就截断 WAL");
        spec.workload = Workload{120, 24, 5};
        spec.options.memtable_limit = 384;
        spec.options.compaction_trigger = 4;
        spec.options.fsync_sst = false;
        spec.options.fsync_manifest = false;
        spec.crash_point = std::string(kFlushWalAfterTruncate);
        spec.occurrence = 2;
        spec.strict = false;
        spec.min_lost = 1;
        spec.note = "预期：丢数据。WAL 先被清空，而 SST/manifest 还在 page cache 里";
    }
    {
        auto& spec = add("F. 错误配置", "X02-manifest-not-synced",
                         "manifest 不 fsync");
        spec.workload = Workload{120, 24, 5};
        spec.options.memtable_limit = 384;
        spec.options.compaction_trigger = 4;
        spec.options.fsync_manifest = false;
        spec.crash_point = std::string(kFlushWalAfterTruncate);
        spec.occurrence = 3;
        spec.strict = false;
        spec.min_lost = 1;
        spec.note = "预期：丢数据。manifest 的 rename 不是持久化屏障，SST 变成孤儿";
    }
    {
        auto& spec = add("F. 错误配置", "X03-sst-not-synced",
                         "manifest 已提交但 SST 没 fsync");
        spec.workload = Workload{120, 24, 5};
        spec.options.memtable_limit = 384;
        spec.options.compaction_trigger = 4;
        spec.options.fsync_sst = false;
        spec.crash_point = std::string(kFlushWalAfterTruncate);
        spec.occurrence = 2;
        spec.expect_corruption = true;
        spec.verify_continuation = false;
        spec.strict = false;
        spec.note = "预期：fail-stop。manifest 指向一个 0 字节 SST，恢复必须拒绝启动";
    }

    return specs;
}

}  // namespace arch::test
