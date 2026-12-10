#include "tiered_storage.hpp"

#include "ledger.hpp"

namespace archdesign {

void TieredStorage::offload(const Ledger& ledger) {
    auto& object = objects_[ledger.id()];
    for (EntryId i = 0; i < static_cast<EntryId>(ledger.entry_count()); ++i) {
        const auto payload = ledger.read(i);
        if (!payload) continue;
        object.push_back(*payload);
        bytes_ += payload->size();
    }
}

std::optional<std::string> TieredStorage::read(LedgerId ledger, EntryId entry) const {
    auto it = objects_.find(ledger);
    if (it == objects_.end() || entry < 0 ||
        static_cast<std::size_t>(entry) >= it->second.size()) {
        return std::nullopt;
    }
    return it->second[static_cast<std::size_t>(entry)];
}

std::size_t TieredStorage::ledger_count() const { return objects_.size(); }

std::size_t TieredStorage::entry_count(LedgerId ledger) const {
    auto it = objects_.find(ledger);
    return it == objects_.end() ? 0 : it->second.size();
}

u64 TieredStorage::bytes() const { return bytes_; }

bool TieredStorage::has(LedgerId ledger) const { return objects_.count(ledger) != 0; }

}  // namespace archdesign
