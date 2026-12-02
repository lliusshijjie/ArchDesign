#include "engine.hpp"

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <utility>

namespace arch {

Engine::Engine(fs::path directory, Options options, CrashInjection* crash)
    : disk_(directory), options_(std::move(options)), crash_(crash) {
    if (options_.memtable_limit == 0) {
        throw std::invalid_argument("memtable_limit must be > 0");
    }
    if (options_.compaction_trigger < 2) {
        throw std::invalid_argument("compaction_trigger must be >= 2");
    }
    if (options_.group_commit == 0) {
        throw std::invalid_argument("group_commit must be >= 1");
    }

    const auto start = std::chrono::steady_clock::now();
    std::error_code error;
    fs::create_directories(directory, error);
    if (error) {
        throw std::runtime_error("cannot create directory: " + error.message());
    }

    recover();
    stats_.open_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
            .count();
}

// ---------------------------------------------------------------- 读路径

std::optional<std::string> Engine::lookup_in_ssts(const std::string& key) const {
    for (auto it = ssts_.rbegin(); it != ssts_.rend(); ++it) {
        const auto position =
            std::lower_bound(it->entries.begin(), it->entries.end(), key,
                             [](const KVEntry& entry, const std::string& value) {
                                 return entry.key < value;
                             });
        if (position != it->entries.end() && position->key == key) {
            return position->tombstone ? std::nullopt
                                       : std::optional<std::string>(position->value);
        }
    }
    return std::nullopt;
}

std::optional<std::string> Engine::get(const std::string& key) const {
    const auto memory = memtable_.find(key);
    if (memory != memtable_.end()) {
        return memory->second;
    }
    return lookup_in_ssts(key);
}

Snapshot Engine::dump() const {
    Snapshot result;
    for (auto it = ssts_.rbegin(); it != ssts_.rend(); ++it) {
        for (const auto& entry : it->entries) {
            if (result.find(entry.key) != result.end()) {
                continue;
            }
            result.emplace(entry.key, entry.tombstone
                                          ? std::nullopt
                                          : std::optional<std::string>(entry.value));
        }
    }
    for (const auto& [key, value] : memtable_) {
        result[key] = value;
    }
    return result;
}

// ---------------------------------------------------------------- 杂项

void Engine::hit(CrashInjection* crash, std::string_view point) {
    if (crash != nullptr) {
        crash->hit(point);
    }
}

void Engine::ensure_open() const {
    if (closed_) {
        throw std::logic_error("engine is closed");
    }
}

Engine::Stats Engine::stats() const {
    Stats result = stats_;
    result.fsyncs = disk_.fsyncs();
    result.ssts = ssts_.size();
    return result;
}

}  // namespace arch
