#include "mini_lsm.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace archdesign {

MiniLSM::MiniLSM(std::filesystem::path directory)
    : MiniLSM(std::move(directory), Options{}) {}

MiniLSM::MiniLSM(std::filesystem::path directory, Options options)
    : directory_(std::move(directory)), options_(options) {
    if (options_.memtable_limit == 0) {
        throw std::invalid_argument("memtable_limit must be > 0");
    }
    if (options_.compaction_trigger < 2) {
        throw std::invalid_argument("compaction_trigger must be >= 2");
    }

    std::error_code ec;
    std::filesystem::create_directories(directory_, ec);
    if (ec) {
        throw std::runtime_error("cannot create LSM directory: " + ec.message());
    }

    wal_path_ = directory_ / "wal.log";
    recover();
    open_wal_append();
}

MiniLSM::~MiniLSM() {
    // WAL 每条记录都已 flush；析构只关闭文件，不强制把 memtable 写成 SST。
    // 这样即使进程退出，下一次打开也能从 WAL 恢复。
    try {
        close_wal();
    } catch (...) {
        // 析构函数不能抛。
    }
}

void MiniLSM::put(const std::string& key, const std::string& value) {
    ensure_open();
    append_wal(false, key, value);
    set_memtable(key, value);
    ++stats_.puts;
    maybe_flush();
}

void MiniLSM::remove(const std::string& key) {
    ensure_open();
    append_wal(true, key, "");
    set_memtable(key, std::nullopt);
    ++stats_.removes;
    maybe_flush();
}

std::optional<std::string> MiniLSM::get(const std::string& key) const {
    if (auto it = memtable_.find(key); it != memtable_.end()) {
        return it->second;
    }

    // 从新到旧扫描 SST；第一个命中的版本决定结果（tombstone 也是命中）。
    for (auto sst = sstables_.rbegin(); sst != sstables_.rend(); ++sst) {
        const auto& entries = sst->entries;
        const auto found = std::lower_bound(
            entries.begin(), entries.end(), key,
            [](const Entry& entry, const std::string& value) {
                return entry.key < value;
            });
        if (found != entries.end() && found->key == key) {
            if (found->tombstone) {
                return std::nullopt;
            }
            return found->value;
        }
    }
    return std::nullopt;
}

void MiniLSM::flush() {
    ensure_open();
    if (memtable_.empty()) {
        return;
    }

    auto sst = write_sst(memtable_, false);
    sstables_.push_back(std::move(sst));
    memtable_.clear();
    memtable_bytes_ = 0;
    reset_wal();
    ++stats_.flushes;

    if (sstables_.size() >= options_.compaction_trigger) {
        compact();
    }
}

void MiniLSM::close() {
    if (closed_) {
        return;
    }
    flush();
    close_wal();
    closed_ = true;
}

MiniLSM::Stats MiniLSM::stats() const {
    Stats result = stats_;
    result.memtable_bytes = memtable_bytes_;
    result.sstables = sstables_.size();
    return result;
}

void MiniLSM::ensure_open() const {
    if (closed_) {
        throw std::logic_error("MiniLSM is closed");
    }
}

void MiniLSM::set_memtable(const std::string& key, std::optional<std::string> value) {
    if (auto it = memtable_.find(key); it != memtable_.end()) {
        memtable_bytes_ -= estimate(it->first, it->second);
    }

    if (value.has_value()) {
        memtable_[key] = std::move(value);
    } else {
        memtable_[key] = std::nullopt;
    }
    memtable_bytes_ += estimate(key, memtable_[key]);
}

std::size_t MiniLSM::estimate(const std::string& key,
                              const std::optional<std::string>& value) {
    return key.size() + (value.has_value() ? value->size() : 0) + 32;
}

void MiniLSM::maybe_flush() {
    if (memtable_bytes_ >= options_.memtable_limit) {
        flush();
    }
}

}  // namespace archdesign
