#include "wal.hpp"

#include <stdexcept>
#include <utility>

namespace archdesign {

Wal::Wal(fs::path path) : path_(std::move(path)) {}

Wal::~Wal() {
    close();
}

RecoveryReport Wal::recover(MemTable& memtable) {
    RecoveryReport report;
    if (!fs::exists(path_)) {
        return report;
    }

    const auto file_size = fs::file_size(path_);
    std::ifstream in(path_, std::ios::binary);
    if (!in) {
        throw std::runtime_error("cannot open WAL for recovery");
    }

    std::uint64_t valid_bytes = 0;
    for (;;) {
        std::uint32_t key_size = 0;
        std::uint32_t value_size = 0;
        std::uint8_t tombstone = 0;
        std::uint32_t checksum = 0;

        if (!in.read(reinterpret_cast<char*>(&key_size), sizeof(key_size)) ||
            !in.read(reinterpret_cast<char*>(&value_size), sizeof(value_size)) ||
            !in.read(reinterpret_cast<char*>(&tombstone), sizeof(tombstone)) ||
            !in.read(reinterpret_cast<char*>(&checksum), sizeof(checksum))) {
            break;
        }

        if (key_size > (1u << 20) || value_size > (1u << 28)) {
            break;  // 防御异常长度
        }

        std::string key(key_size, '\0');
        std::string value(value_size, '\0');
        if (!in.read(key.data(), static_cast<std::streamsize>(key_size)) ||
            !in.read(value.data(), static_cast<std::streamsize>(value_size))) {
            break;
        }

        const std::uint32_t actual = fnv1a(tombstone != 0, key, value);
        if (actual != checksum) {
            break;  // 校验失败：尾部损坏，保守截断
        }

        memtable[key] = tombstone
                            ? std::nullopt
                            : std::optional<std::string>(std::move(value));
        ++report.records;
        valid_bytes += 4 + 4 + 1 + 4 + key_size + value_size;
    }

    in.close();
    if (valid_bytes < file_size) {
        report.truncated_bytes = file_size - valid_bytes;
        fs::resize_file(path_, valid_bytes);
    }
    return report;
}

void Wal::open_append() {
    out_.open(path_, std::ios::binary | std::ios::app);
    if (!out_) {
        throw std::runtime_error("cannot open WAL for append");
    }
}

void Wal::append(bool tombstone, std::string_view key, std::string_view value) {
    if (!out_.is_open()) {
        throw std::logic_error("WAL is not open");
    }
    if (key.size() > (1u << 20) || value.size() > (1u << 28)) {
        throw std::length_error("key/value too large");
    }

    const auto key_size = static_cast<std::uint32_t>(key.size());
    const auto value_size = static_cast<std::uint32_t>(value.size());
    const std::uint8_t flag = tombstone ? 1 : 0;
    const std::uint32_t checksum = fnv1a(tombstone, key, value);

    out_.write(reinterpret_cast<const char*>(&key_size), sizeof(key_size));
    out_.write(reinterpret_cast<const char*>(&value_size), sizeof(value_size));
    out_.write(reinterpret_cast<const char*>(&flag), sizeof(flag));
    out_.write(reinterpret_cast<const char*>(&checksum), sizeof(checksum));
    out_.write(key.data(), static_cast<std::streamsize>(key.size()));
    out_.write(value.data(), static_cast<std::streamsize>(value.size()));
    out_.flush();
    if (!out_) {
        throw std::runtime_error("WAL append failed");
    }
}

void Wal::reset() {
    close();
    std::ofstream truncate(path_, std::ios::binary | std::ios::trunc);
    truncate.close();
    open_append();
}

void Wal::close() {
    if (out_.is_open()) {
        out_.flush();
        out_.close();
    }
}

std::uint32_t Wal::fnv1a(bool tombstone, std::string_view key,
                         std::string_view value) {
    std::uint32_t hash = 2166136261u;
    const auto mix = [&](std::uint8_t byte) {
        hash ^= byte;
        hash *= 16777619u;
    };
    mix(tombstone ? 1u : 0u);
    for (const unsigned char byte : key) {
        mix(byte);
    }
    for (const unsigned char byte : value) {
        mix(byte);
    }
    return hash;
}

}  // namespace archdesign
