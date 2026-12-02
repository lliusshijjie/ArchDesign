#include "engine.hpp"

#include <map>
#include <utility>

namespace arch {

// ---------------------------------------------------------------- 写路径

void Engine::append_wal(bool tombstone, std::string_view key, std::string_view value) {
    hit(crash_, kWalBeforeAppend);
    const auto record = encode_wal_record(tombstone, key, value);
    disk_.append(std::string(wal_file), record, false);
    stats_.wal_bytes += record.size();
    hit(crash_, kWalAfterAppend);

    if (options_.fsync_wal) {
        ++wal_records_since_sync_;
        if (wal_records_since_sync_ >= options_.group_commit) {
            disk_.sync_file(std::string(wal_file));
            wal_records_since_sync_ = 0;
        }
    }
    hit(crash_, kWalAfterDurability);
}

void Engine::apply_memtable(const std::string& key, std::optional<std::string> value) {
    const auto it = memtable_.find(key);
    if (it != memtable_.end()) {
        memtable_bytes_ -= entry_cost(it->first, it->second);
    }
    const auto [position, inserted] = memtable_.insert_or_assign(key, std::move(value));
    (void)inserted;
    memtable_bytes_ += entry_cost(position->first, position->second);
}

std::size_t Engine::entry_cost(const std::string& key,
                               const std::optional<std::string>& value) const {
    return key.size() + (value.has_value() ? value->size() : 0) + 32;
}

void Engine::put(const std::string& key, std::string_view value) {
    ensure_open();
    append_wal(false, key, value);
    apply_memtable(key, std::string(value));
    hit(crash_, kWalAfterMemtable);
    ++stats_.puts;
    stats_.user_bytes += key.size() + value.size();
    if (memtable_bytes_ >= options_.memtable_limit) {
        flush();
    }
}

void Engine::erase(const std::string& key) {
    ensure_open();
    append_wal(true, key, std::string_view{});
    apply_memtable(key, std::nullopt);
    hit(crash_, kWalAfterMemtable);
    ++stats_.erases;
    stats_.user_bytes += key.size();
    if (memtable_bytes_ >= options_.memtable_limit) {
        flush();
    }
}

void Engine::flush() {
    ensure_open();
    if (memtable_.empty()) {
        return;
    }

    std::vector<KVEntry> entries;
    entries.reserve(memtable_.size());
    for (const auto& [key, value] : memtable_) {
        entries.push_back(KVEntry{key, value.value_or(""), !value.has_value()});
    }

    const auto id = next_sst_id_++;
    const auto name = sst_name(id);
    const auto payload = serialize_sst(entries);

    // 1. 先写临时文件并落盘：此刻它还是“没人认识的垃圾”，丢掉也无所谓。
    disk_.write_file(name + ".tmp", payload, options_.fsync_sst);
    stats_.sst_bytes += payload.size();
    hit(crash_, kFlushSstBeforeRename);

    // 2. rename 是发布动作：要么看不到，要么完整可见。
    disk_.atomic_replace(name + ".tmp", name);
    hit(crash_, kFlushSstAfterRename);

    // 3. 提交 manifest：这一步之后，新的 SST 才算“官方数据”。
    manifest_.push_back(SSTRef{id, entries.size()});
    ssts_.push_back(SSTable{id, std::move(entries)});
    commit_manifest(kFlushManifestBeforeCommit, kFlushManifestAfterCommit);

    // 4. manifest 落盘之后，才可以丢弃内存里的副本和 WAL。
    memtable_.clear();
    memtable_bytes_ = 0;
    hit(crash_, kFlushWalBeforeTruncate);
    disk_.truncate(std::string(wal_file), 0, true);
    wal_records_since_sync_ = 0;
    hit(crash_, kFlushWalAfterTruncate);
    ++stats_.flushes;

    if (manifest_.size() >= options_.compaction_trigger) {
        compact();
    }
}

void Engine::commit_manifest(std::string_view before_commit, std::string_view after_commit) {
    const auto blob = serialize_manifest();
    disk_.write_file(std::string(manifest_temp), blob, options_.fsync_manifest);
    stats_.manifest_bytes += blob.size();
    hit(crash_, before_commit);
    disk_.atomic_replace(std::string(manifest_temp), std::string(manifest_file));
    hit(crash_, after_commit);
}

void Engine::compact() {
    if (ssts_.size() < 2) {
        return;
    }

    // 全量合并：从新到旧，每个 key 保留第一次出现的版本。
    // 合并的是“全部” SST，最老的一层也在里面，所以 tombstone 可以安全丢弃。
    std::map<std::string, KVEntry> merged;
    for (auto it = ssts_.rbegin(); it != ssts_.rend(); ++it) {
        for (const auto& entry : it->entries) {
            if (merged.find(entry.key) != merged.end()) {
                continue;
            }
            merged.emplace(entry.key, entry);
        }
    }

    std::vector<KVEntry> entries;
    entries.reserve(merged.size());
    for (auto& [key, entry] : merged) {
        (void)key;
        if (entry.tombstone) {
            continue;
        }
        entries.push_back(entry);
    }

    const auto id = next_sst_id_++;
    const auto name = sst_name(id);
    const auto payload = serialize_sst(entries);
    disk_.write_file(name + ".tmp", payload, options_.fsync_sst);
    stats_.sst_bytes += payload.size();
    hit(crash_, kCompactSstBeforeRename);
    disk_.atomic_replace(name + ".tmp", name);
    hit(crash_, kCompactSstAfterRename);

    const auto old_manifest = manifest_;
    manifest_.clear();
    manifest_.push_back(SSTRef{id, entries.size()});
    ssts_.clear();
    ssts_.push_back(SSTable{id, std::move(entries)});
    commit_manifest(kCompactManifestBeforeCommit, kCompactManifestAfterCommit);

    // 新 manifest 已经落盘；旧 SST 现在只是垃圾。
    for (const auto& ref : old_manifest) {
        disk_.remove(sst_name(ref.id));
    }
    hit(crash_, kCompactOldDeleted);
    ++stats_.compactions;
}

void Engine::close() {
    if (closed_) {
        return;
    }
    flush();
    if (wal_records_since_sync_ > 0) {
        disk_.sync_file(std::string(wal_file));
        wal_records_since_sync_ = 0;
    }
    closed_ = true;
}

void Engine::power_loss() {
    disk_.power_loss();
}

}  // namespace arch
