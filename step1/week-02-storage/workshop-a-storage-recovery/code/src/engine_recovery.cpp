#include "engine.hpp"

#include <algorithm>
#include <exception>
#include <istream>
#include <sstream>
#include <utility>

namespace arch {

namespace {

constexpr std::size_t kMaxKeyBytes = 1u << 20;
constexpr std::size_t kMaxValueBytes = 1u << 24;
// magic(4) + count(4)
constexpr std::size_t kSstHeaderBytes = 8;

} // namespace

// ---------------------------------------------------------------- 恢复

void Engine::recover() {
    // 0. 上次崩溃留下的临时文件（SST.tmp / MANIFEST.tmp）一律不可信。
    for (const auto& name : disk_.list()) {
        if (name.size() > 4 && name.compare(name.size() - 4, 4, ".tmp") == 0) {
            disk_.remove(name);
            ++stats_.temp_files_removed;
        }
    }

    // 1. manifest 是唯一真相来源；没有 manifest 就等于没有 SST。
    load_manifest();

    // 2. 只加载 manifest 引用的 SST，并逐个校验。
    for (const auto& ref : manifest_) {
        load_sst(ref.id);
    }

    // 3. 没有被引用的 SST 是崩溃留下的孤儿：文件在，但它属于“未提交的 flush/compaction”。
    remove_extra_files();

    // 4. WAL 重放。坏尾在这里被截断，后面的追加才不会继续污染。
    replay_wal();
}

void Engine::load_manifest() {
    if (!disk_.exists(std::string(manifest_file))) {
        return;
    }
    const auto blob = disk_.read_file(std::string(manifest_file));
    if (blob.empty()) {
        // 从未成功提交过：等价于“还没有任何 SST”。
        return;
    }

    const auto crc_pos = blob.rfind("CRC ");
    if (crc_pos == std::string::npos || crc_pos == 0) {
        throw Corruption("manifest: missing checksum line");
    }
    std::uint32_t expected = 0;
    try {
        expected = static_cast<std::uint32_t>(std::stoul(blob.substr(crc_pos + 4), nullptr, 16));
    } catch (const std::exception&) {
        throw Corruption("manifest: bad checksum line");
    }
    const std::string_view prefix(blob.data(), crc_pos);
    if (crc32(prefix) != expected) {
        throw Corruption("manifest: checksum mismatch");
    }

    std::istringstream lines{std::string(prefix)};
    std::string line;
    if (!std::getline(lines, line) || line != std::string(kManifestMagic)) {
        throw Corruption("manifest: bad header");
    }
    while (std::getline(lines, line)) {
        if (line.empty()) {
            continue;
        }
        std::istringstream fields{line};
        std::string tag;
        SSTRef ref;
        fields >> tag >> ref.id >> ref.entries;
        if (tag != "sst" || !fields) {
            throw Corruption("manifest: bad entry: " + line);
        }
        manifest_.push_back(ref);
        next_sst_id_ = std::max(next_sst_id_, ref.id + 1);
    }
}

void Engine::load_sst(std::uint64_t id) {
    const auto name = sst_name(id);
    if (!disk_.exists(name)) {
        throw Corruption("manifest references missing sst: " + name);
    }
    const auto blob = disk_.read_file(name);
    if (blob.size() < kSstHeaderBytes + 4) {
        throw Corruption("sst too small: " + name);
    }
    const std::string_view view(blob);
    if (read_u32(view, 0) != kSstMagic) {
        throw Corruption("sst magic mismatch: " + name);
    }
    const auto count = read_u32(view, 4);
    const auto payload_size = blob.size() - 4;
    if (crc32(view.substr(0, payload_size)) != read_u32(view, payload_size)) {
        throw Corruption("sst checksum mismatch: " + name);
    }

    SSTable table;
    table.id = id;
    table.entries.reserve(count);
    std::size_t offset = kSstHeaderBytes;
    for (std::uint32_t index = 0; index < count; ++index) {
        if (offset + 9 > payload_size) {
            throw Corruption("sst truncated entry header: " + name);
        }
        const auto key_size = read_u32(view, offset);
        const auto value_size = read_u32(view, offset + 4);
        const bool tombstone = read_u8(view, offset + 8) != 0;
        offset += 9;
        if (key_size > kMaxKeyBytes || value_size > kMaxValueBytes ||
            offset + key_size + value_size > payload_size) {
            throw Corruption("sst entry out of range: " + name);
        }
        KVEntry entry;
        entry.key.assign(view.data() + offset, key_size);
        offset += key_size;
        entry.value.assign(view.data() + offset, value_size);
        offset += value_size;
        entry.tombstone = tombstone;
        table.entries.push_back(std::move(entry));
    }
    if (offset != payload_size) {
        throw Corruption("sst trailing bytes: " + name);
    }
    const bool sorted = std::is_sorted(
        table.entries.begin(), table.entries.end(),
        [](const KVEntry& left, const KVEntry& right) { return left.key < right.key; });
    if (!sorted) {
        throw Corruption("sst keys are not sorted: " + name);
    }
    ssts_.push_back(std::move(table));
}

void Engine::remove_extra_files() {
    for (const auto& name : disk_.list()) {
        if (!name.starts_with("sst-") || !name.ends_with(".dat")) {
            continue;
        }
        std::uint64_t id = 0;
        try {
            id = std::stoull(name.substr(4, name.size() - 8));
        } catch (const std::exception&) {
            continue;
        }
        const bool referenced =
            std::any_of(manifest_.begin(), manifest_.end(),
                        [id](const SSTRef& ref) { return ref.id == id; });
        if (!referenced) {
            disk_.remove(name);
            ++stats_.orphan_ssts_removed;
        }
    }
}

void Engine::replay_wal() {
    const auto name = std::string(wal_file);
    if (!disk_.exists(name)) {
        return;
    }
    const auto blob = disk_.read_file(name);
    const std::string_view view(blob);
    std::size_t offset = 0;
    std::uint64_t valid_bytes = 0;

    while (offset + kWalHeaderBytes <= view.size()) {
        if (read_u32(view, offset) != kWalMagic) {
            break;
        }
        const bool tombstone = read_u8(view, offset + 4) != 0;
        const auto key_size = read_u32(view, offset + 5);
        const auto value_size = read_u32(view, offset + 9);
        const auto checksum = read_u32(view, offset + 13);
        if (key_size > kMaxKeyBytes || value_size > kMaxValueBytes) {
            break;
        }
        const auto record_size =
            kWalHeaderBytes + static_cast<std::size_t>(key_size) + value_size;
        if (offset + record_size > view.size()) {
            break;  // 尾部只写了一半
        }
        const auto key = view.substr(offset + kWalHeaderBytes, key_size);
        const auto value = view.substr(offset + kWalHeaderBytes + key_size, value_size);

        std::string covered(view.substr(offset + 4, 9));  // type + klen + vlen
        covered.append(key.data(), key.size());
        covered.append(value.data(), value.size());
        if (crc32(covered) != checksum) {
            break;  // 校验失败：从这里开始不可信
        }

        apply_memtable(std::string(key), tombstone ? std::nullopt
                                                   : std::optional<std::string>(std::string(value)));
        ++stats_.wal_records_replayed;
        offset += record_size;
        valid_bytes = offset;
    }

    if (valid_bytes < view.size()) {
        stats_.wal_truncated_bytes = view.size() - valid_bytes;
        disk_.truncate(name, valid_bytes, true);
    }
}

}  // namespace arch
