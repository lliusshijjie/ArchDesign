#include "mini_lsm.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace archdesign {

void MiniLSM::append_wal(bool tombstone,
                         const std::string& key,
                         const std::string& value) {
    if (!wal_out_.is_open()) {
        throw std::runtime_error("WAL is not open");
    }
    if (key.size() > kMaxField || value.size() > kMaxField) {
        throw std::length_error("key/value too large for teaching WAL");
    }

    const std::uint32_t key_size = static_cast<std::uint32_t>(key.size());
    const std::uint32_t value_size = static_cast<std::uint32_t>(value.size());
    const std::uint8_t flag = tombstone ? 1 : 0;

    wal_out_.write(reinterpret_cast<const char*>(&key_size), sizeof(key_size));
    wal_out_.write(reinterpret_cast<const char*>(&value_size), sizeof(value_size));
    wal_out_.write(reinterpret_cast<const char*>(&flag), sizeof(flag));
    wal_out_.write(key.data(), static_cast<std::streamsize>(key.size()));
    if (!tombstone) {
        wal_out_.write(value.data(), static_cast<std::streamsize>(value.size()));
    }
    wal_out_.flush();
    if (!wal_out_) {
        throw std::runtime_error("failed to write WAL");
    }
}

void MiniLSM::reset_wal() {
    if (wal_out_.is_open()) {
        wal_out_.close();
    }

    std::ofstream truncate(wal_path_, std::ios::binary | std::ios::trunc);
    truncate.close();
    open_wal_append();
}

void MiniLSM::open_wal_append() {
    wal_out_.open(wal_path_, std::ios::binary | std::ios::app);
    if (!wal_out_) {
        throw std::runtime_error("cannot open WAL for append");
    }
}

void MiniLSM::close_wal() {
    if (wal_out_.is_open()) {
        wal_out_.flush();
        wal_out_.close();
    }
}

void MiniLSM::recover() {
    std::vector<std::pair<std::uint64_t, std::filesystem::path>> files;
    for (const auto& item : std::filesystem::directory_iterator(directory_)) {
        if (!item.is_regular_file()) {
            continue;
        }
        const auto name = item.path().filename().string();
        if (name.rfind("sst-", 0) != 0 || item.path().extension() != ".dat") {
            continue;
        }
        const auto id_text = name.substr(4, name.find('.') - 4);
        try {
            files.emplace_back(std::stoull(id_text), item.path());
        } catch (...) {
            // 忽略不是本实现命名的文件。
        }
    }

    std::sort(files.begin(), files.end());
    for (const auto& [id, path] : files) {
        auto sst = load_sst(path);
        sst.id = id;
        next_sst_id_ = std::max(next_sst_id_, id + 1);
        sstables_.push_back(std::move(sst));
    }

    std::ifstream wal(wal_path_, std::ios::binary);
    if (!wal) {
        return;
    }

    for (;;) {
        std::uint32_t key_size = 0;
        std::uint32_t value_size = 0;
        std::uint8_t tombstone = 0;
        if (!wal.read(reinterpret_cast<char*>(&key_size), sizeof(key_size))) {
            break;
        }
        if (!wal.read(reinterpret_cast<char*>(&value_size), sizeof(value_size)) ||
            !wal.read(reinterpret_cast<char*>(&tombstone), sizeof(tombstone))) {
            break;  // 部分尾部记录，忽略
        }
        if (key_size > 1u << 24 || value_size > 1u << 28) {
            break;  // 防御损坏/异常长度
        }

        std::string key(key_size, '\0');
        std::string value(value_size, '\0');
        if (!wal.read(key.data(), static_cast<std::streamsize>(key_size))) {
            break;
        }
        if (!wal.read(value.data(), static_cast<std::streamsize>(value_size))) {
            break;
        }

        set_memtable(key, tombstone ? std::nullopt
                                   : std::optional<std::string>(std::move(value)));
        ++stats_.recovered_wal_records;
    }
}

}  // namespace archdesign
