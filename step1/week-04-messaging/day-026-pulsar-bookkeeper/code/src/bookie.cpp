#include "bookie.hpp"

namespace archdesign {

bool Bookie::append(LedgerId ledger, EntryId entry, const std::string& payload) {
    if (!alive_) return false;
    auto& entries = ledgers_[ledger];
    if (entry != static_cast<EntryId>(entries.size())) return false;
    entries.push_back(payload);
    return true;
}

std::optional<std::string> Bookie::read(LedgerId ledger, EntryId entry) const {
    if (!alive_) return std::nullopt;
    auto it = ledgers_.find(ledger);
    if (it == ledgers_.end() || entry < 0 ||
        static_cast<std::size_t>(entry) >= it->second.size()) {
        return std::nullopt;
    }
    return it->second[static_cast<std::size_t>(entry)];
}

bool Bookie::has_ledger(LedgerId ledger) const { return ledgers_.count(ledger) != 0; }

std::size_t Bookie::entry_count(LedgerId ledger) const {
    auto it = ledgers_.find(ledger);
    return it == ledgers_.end() ? 0 : it->second.size();
}

void Bookie::set_alive(bool alive) { alive_ = alive; }

bool Bookie::alive() const { return alive_; }

}  // namespace archdesign
