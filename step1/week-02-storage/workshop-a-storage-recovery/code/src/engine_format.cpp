#include "engine.hpp"

#include <cstdio>

namespace arch {

// ---------------------------------------------------------------- 编码

std::string Engine::sst_name(std::uint64_t id) {
    char name[32];
    std::snprintf(name, sizeof(name), "sst-%06llu.dat",
                  static_cast<unsigned long long>(id));
    return name;
}

std::string Engine::encode_wal_record(bool tombstone, std::string_view key,
                                      std::string_view value) const {
    std::string out;
    out.reserve(kWalHeaderBytes + key.size() + value.size());
    put_u32(out, kWalMagic);
    put_u8(out, tombstone ? 1u : 0u);
    put_u32(out, static_cast<std::uint32_t>(key.size()));
    put_u32(out, static_cast<std::uint32_t>(value.size()));

    std::string covered(out.substr(4));  // type + key_len + value_len
    covered.append(key.data(), key.size());
    covered.append(value.data(), value.size());
    put_u32(out, crc32(covered));

    out.append(key.data(), key.size());
    out.append(value.data(), value.size());
    return out;
}

std::string Engine::serialize_sst(const std::vector<KVEntry>& entries) const {
    std::string blob;
    put_u32(blob, kSstMagic);
    put_u32(blob, static_cast<std::uint32_t>(entries.size()));
    for (const auto& entry : entries) {
        put_u32(blob, static_cast<std::uint32_t>(entry.key.size()));
        put_u32(blob, static_cast<std::uint32_t>(entry.value.size()));
        put_u8(blob, entry.tombstone ? 1u : 0u);
        blob.append(entry.key);
        blob.append(entry.value);
    }
    put_u32(blob, crc32(blob));
    return blob;
}

std::string Engine::serialize_manifest() const {
    std::string blob{kManifestMagic};
    blob.push_back('\n');
    for (const auto& ref : manifest_) {
        blob += "sst " + std::to_string(ref.id) + " " + std::to_string(ref.entries);
        blob.push_back('\n');
    }
    char line[32];
    std::snprintf(line, sizeof(line), "CRC %08x\n", crc32(blob));
    blob += line;
    return blob;
}

}  // namespace arch
