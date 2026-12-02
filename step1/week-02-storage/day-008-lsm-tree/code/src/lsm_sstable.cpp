#include "mini_lsm.hpp"

#include <cstdio>
#include <stdexcept>
#include <utility>

namespace archdesign {

std::filesystem::path MiniLSM::sst_path(std::uint64_t id) const {
    char name[32];
    std::snprintf(name, sizeof(name), "sst-%06llu.dat",
                  static_cast<unsigned long long>(id));
    return directory_ / name;
}

MiniLSM::SSTable MiniLSM::write_sst(
    const std::map<std::string, std::optional<std::string>>& entries,
    bool drop_tombstones) {
    SSTable sst;
    sst.id = next_sst_id_++;
    sst.path = sst_path(sst.id);

    for (const auto& [key, value] : entries) {
        if (!value.has_value() && drop_tombstones) {
            continue;
        }
        sst.entries.push_back(Entry{key, value.value_or(""), !value.has_value()});
    }
    write_sst_file(sst);
    return sst;
}

void MiniLSM::write_sst_file(const SSTable& sst) const {
    std::ofstream out(sst.path, std::ios::binary | std::ios::trunc);
    if (!out) {
        throw std::runtime_error("cannot create SST");
    }

    const std::uint32_t count =
        static_cast<std::uint32_t>(sst.entries.size());
    out.write(reinterpret_cast<const char*>(&kSstMagic), sizeof(kSstMagic));
    out.write(reinterpret_cast<const char*>(&count), sizeof(count));

    for (const auto& entry : sst.entries) {
        const std::uint32_t key_size =
            static_cast<std::uint32_t>(entry.key.size());
        const std::uint32_t value_size =
            static_cast<std::uint32_t>(entry.value.size());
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
        std::filesystem::remove(sst.path, ec);
        throw std::runtime_error("failed to write SST");
    }
}

MiniLSM::SSTable MiniLSM::load_sst(const std::filesystem::path& path) const {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw std::runtime_error("cannot open SST: " + path.string());
    }

    std::uint32_t magic = 0;
    std::uint32_t count = 0;
    in.read(reinterpret_cast<char*>(&magic), sizeof(magic));
    in.read(reinterpret_cast<char*>(&count), sizeof(count));
    if (magic != kSstMagic) {
        throw std::runtime_error("bad SST magic: " + path.string());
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

        Entry entry;
        entry.key.resize(key_size);
        entry.value.resize(value_size);
        entry.tombstone = tombstone != 0;
        in.read(entry.key.data(), static_cast<std::streamsize>(key_size));
        in.read(entry.value.data(), static_cast<std::streamsize>(value_size));
        if (!in) {
            throw std::runtime_error("truncated SST: " + path.string());
        }
        sst.entries.push_back(std::move(entry));
    }
    return sst;
}

void MiniLSM::compact() {
    if (sstables_.size() < 2) {
        return;
    }

    // 新 SST 在前，所以每个 key 第一次出现就是最新版本。
    std::map<std::string, std::optional<std::string>> merged;
    for (auto it = sstables_.rbegin(); it != sstables_.rend(); ++it) {
        for (const auto& entry : it->entries) {
            if (merged.find(entry.key) != merged.end()) {
                continue;
            }
            if (entry.tombstone) {
                merged.emplace(entry.key, std::nullopt);
            } else {
                merged.emplace(entry.key, entry.value);
            }
        }
    }

    const auto old_files = sstables_;
    auto compacted = write_sst(merged, true);  // 全量合并，可丢 tombstone
    sstables_.clear();
    if (!compacted.entries.empty()) {
        sstables_.push_back(std::move(compacted));
    }

    for (const auto& old : old_files) {
        std::error_code ec;
        std::filesystem::remove(old.path, ec);
    }
    ++stats_.compactions;
}

}  // namespace archdesign
