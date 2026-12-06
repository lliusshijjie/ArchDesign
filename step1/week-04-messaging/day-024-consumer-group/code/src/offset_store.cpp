#include "offset_store.hpp"

#include <stdexcept>

namespace archdesign {

void OffsetStore::set_log_end(Partition partition, Offset end) {
    log_end_[partition] = end;
}

void OffsetStore::commit(const std::string& group, const std::string& member,
                         Generation generation, const std::map<Partition, Offset>& offsets) {
    for (const auto& [partition, offset] : offsets) {
        if (offset < 0) throw std::invalid_argument("offset must be non-negative");
        commits_[{group, partition}] = Commit{offset, generation, member};
    }
}

std::optional<Offset> OffsetStore::fetch(const std::string& group, Partition partition) const {
    auto it = commits_.find({group, partition});
    if (it == commits_.end()) return std::nullopt;
    return it->second.offset;
}

std::optional<Offset> OffsetStore::fetch_or_reset(const std::string& group, Partition partition,
                                                  ResetPolicy policy) const {
    if (const auto committed = fetch(group, partition); committed) return committed;
    if (policy == ResetPolicy::None) return std::nullopt;
    if (policy == ResetPolicy::Earliest) return 0;
    auto it = log_end_.find(partition);
    return it == log_end_.end() ? 0 : it->second;
}

Generation OffsetStore::committed_generation(const std::string& group,
                                              Partition partition) const {
    auto it = commits_.find({group, partition});
    return it == commits_.end() ? -1 : it->second.generation;
}

std::size_t OffsetStore::committed_count() const { return commits_.size(); }

}  // namespace archdesign
