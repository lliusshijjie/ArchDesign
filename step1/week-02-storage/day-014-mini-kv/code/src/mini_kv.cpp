#include "mini_kv.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace archdesign {

MiniKV::MiniKV(fs::path directory)
    : MiniKV(std::move(directory), Options{}) {}

MiniKV::MiniKV(fs::path directory, Options options)
    : directory_(std::move(directory)),
      wal_(directory_ / "wal.log"),
      options_(options) {
    if (options_.memtable_limit == 0) {
        throw std::invalid_argument("memtable_limit must be > 0");
    }
    if (options_.compaction_trigger < 2) {
        throw std::invalid_argument("compaction_trigger must be >= 2");
    }

    std::error_code ec;
    fs::create_directories(directory_, ec);
    if (ec) {
        throw std::runtime_error("cannot create directory: " + ec.message());
    }

    load_sstables();
    const auto report = wal_.recover(memtable_);
    stats_.recovered_wal_records = report.records;
    stats_.truncated_wal_bytes = report.truncated_bytes;
    wal_.open_append();
    rebuild_memtable_bytes();
}

MiniKV::~MiniKV() {
    // 只关闭 WAL，不强制 flush：模拟进程退出，靠 WAL 恢复。
    wal_.close();
}

void MiniKV::put(const std::string& key, const std::string& value) {
    ensure_open();
    wal_.append(false, key, value);
    set_memtable(key, value);
    ++stats_.puts;
    maybe_flush();
}

void MiniKV::erase(const std::string& key) {
    ensure_open();
    wal_.append(true, key, "");
    set_memtable(key, std::nullopt);
    ++stats_.removes;
    maybe_flush();
}

std::optional<std::string> MiniKV::get(const std::string& key) const {
    const auto mem = memtable_.find(key);
    if (mem != memtable_.end()) {
        return mem->second;
    }
    for (auto it = sstables_.rbegin(); it != sstables_.rend(); ++it) {
        const auto found = std::lower_bound(
            it->entries.begin(), it->entries.end(), key,
            [](const KVEntry& entry, const std::string& value) {
                return entry.key < value;
            });
        if (found != it->entries.end() && found->key == key) {
            return found->tombstone
                       ? std::nullopt
                       : std::optional<std::string>(found->value);
        }
    }
    return std::nullopt;
}

void MiniKV::flush() {
    ensure_open();
    if (memtable_.empty()) {
        return;
    }
    auto sst = write_sst(memtable_);
    sstables_.push_back(std::move(sst));
    memtable_.clear();
    memtable_bytes_ = 0;
    wal_.reset();
    ++stats_.flushes;
    if (sstables_.size() >= options_.compaction_trigger) {
        compact();
    }
}

void MiniKV::close() {
    if (closed_) {
        return;
    }
    flush();
    wal_.close();
    closed_ = true;
}

MiniKV::Stats MiniKV::stats() const {
    Stats result = stats_;
    result.memtable_bytes = memtable_bytes_;
    result.sstables = sstables_.size();
    return result;
}

void MiniKV::ensure_open() const {
    if (closed_) {
        throw std::logic_error("MiniKV is closed");
    }
}

std::size_t MiniKV::estimate(const std::string& key,
                             const std::optional<std::string>& value) {
    return key.size() + (value.has_value() ? value->size() : 0) + 32;
}

void MiniKV::set_memtable(const std::string& key, std::optional<std::string> value) {
    const auto it = memtable_.find(key);
    if (it != memtable_.end()) {
        memtable_bytes_ -= estimate(it->first, it->second);
    }
    memtable_[key] = std::move(value);
    memtable_bytes_ += estimate(key, memtable_[key]);
}

void MiniKV::rebuild_memtable_bytes() {
    memtable_bytes_ = 0;
    for (const auto& [key, value] : memtable_) {
        memtable_bytes_ += estimate(key, value);
    }
}

void MiniKV::maybe_flush() {
    if (memtable_bytes_ >= options_.memtable_limit) {
        flush();
    }
}

}  // namespace archdesign
