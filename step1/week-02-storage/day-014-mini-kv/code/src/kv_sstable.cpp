#include "mini_kv.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <utility>

namespace archdesign {

fs::path MiniKV::sst_path(std::uint64_t id) const {
    char name[32];
    std::snprintf(name, sizeof(name), "sst-%06llu.dat",
                  static_cast<unsigned long long>(id));
    return directory_ / name;
}

SSTable MiniKV::write_sst(const MemTable& memtable) {
    SSTable sst;
    sst.id = next_sst_id_++;
    sst.path = sst_path(sst.id);

    for (const auto& [key, value] : memtable) {
        sst.entries.push_back(
            KVEntry{key, value.value_or(""), !value.has_value()});
    }

    std::ofstream out(sst.path, std::ios::binary | std::ios::trunc);
    if (!out) {
        throw std::runtime_error("cannot create SST");
    }
    const auto count = static_cast<std::uint32_t>(sst.entries.size());
    out.write(reinterpret_cast<const char*>(&kSstMagic), sizeof(kSstMagic));
    out.write(reinterpret_cast<const char*>(&count), sizeof(count));
    for (const auto& entry : sst.entries) {
        const auto key_size = static_cast<std::uint32_t>(entry.key.size());
        const auto value_size = static_cast<std::uint32_t>(entry.value.size());
        const std::uint8_t tombstone = entry.tombstone ? 1 : 0;
        out.write(reinterpret_cast<const char*>(&key_size), sizeof(key_size));
        out.write(reinterpret_cast<const char*>(&value_size), sizeof(value_size));
        out.write(reinterpret_cast<const char*>(&tombstone), sizeof(tombstone));
        out.write(entry.key.data(), static_cast<std::streamsize>(entry.key.size()));
        out.write(entry.value.data(),
                  static_cast<std::streamsize>(entry.value.size()));
    }
    out.flush();
    if (!out) {
        std::error_code ec;
        fs::remove(sst.path, ec);
        throw std::runtime_error("failed to write SST");
    }
    return sst;
}

SSTable MiniKV::load_sst(const fs::path& path) const {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw std::runtime_error("cannot open SST: " + path.string());
    }
    std::uint32_t magic = 0;
    std::uint32_t count = 0;
    in.read(reinterpret_cast<char*>(&magic), sizeof(magic));
    in.read(reinterpret_cast<char*>(&count), sizeof(count));
    if (magic != kSstMagic) {
        throw std::runtime_error("bad SST magic");
    }

    SSTable sst;
    sst.path = path;
    sst.entries.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t key_size = 0;
        std::uint32_t value_size = 0;
        std::uint8_t tombstone = 0;
        in.read(reinterpret_cast<char*>(&key_size), sizeof(key_size));
        in.read(reinterpret_cast<char*>(&value_size), sizeof(value_size));
        in.read(reinterpret_cast<char*>(&tombstone), sizeof(tombstone));
        KVEntry entry;
        entry.key.resize(key_size);
        entry.value.resize(value_size);
        entry.tombstone = tombstone != 0;
        in.read(entry.key.data(), static_cast<std::streamsize>(key_size));
        in.read(entry.value.data(), static_cast<std::streamsize>(value_size));
        if (!in) {
            throw std::runtime_error("truncated SST");
        }
        sst.entries.push_back(std::move(entry));
    }
    return sst;
}

void MiniKV::load_sstables() {
    std::vector<std::pair<std::uint64_t, fs::path>> files;
    for (const auto& item : fs::directory_iterator(directory_)) {
        if (!item.is_regular_file()) {
            continue;
        }
        const auto name = item.path().filename().string();
        if (name.rfind("sst-", 0) != 0 ||
            item.path().extension() != ".dat") {
            continue;
        }
        const auto id_text = name.substr(4, name.find('.') - 4);
        try {
            files.emplace_back(std::stoull(id_text), item.path());
        } catch (...) {
            // 忽略非本实现命名的文件
        }
    }
    std::sort(files.begin(), files.end());
    for (const auto& [id, path] : files) {
        auto sst = load_sst(path);
        sst.id = id;
        next_sst_id_ = std::max(next_sst_id_, id + 1);
        sstables_.push_back(std::move(sst));
    }
}

void MiniKV::compact() {
    if (sstables_.size() < 2) {
        return;
    }

    MemTable merged;
    for (auto it = sstables_.rbegin(); it != sstables_.rend(); ++it) {
        for (const auto& entry : it->entries) {
            if (merged.find(entry.key) != merged.end()) {
                continue;
            }
            merged.emplace(entry.key,
                           entry.tombstone
                               ? std::nullopt
                               : std::optional<std::string>(entry.value));
        }
    }

    const auto old_ssts = sstables_;
    auto compacted = write_sst(merged);
    sstables_.clear();
    if (!compacted.entries.empty()) {
        sstables_.push_back(std::move(compacted));
    }
    for (const auto& old : old_ssts) {
        std::error_code ec;
        fs::remove(old.path, ec);
    }
    ++stats_.compactions;
}

}  // namespace archdesign
