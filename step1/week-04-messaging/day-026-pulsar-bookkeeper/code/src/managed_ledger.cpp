#include "managed_ledger.hpp"

#include <algorithm>

namespace archdesign {

ManagedLedger::ManagedLedger(BookKeeper& bookkeeper, TieredStorage& tiered, ManagedConfig config)
    : bookkeeper_(bookkeeper), tiered_(tiered), config_(config) {}

std::shared_ptr<Ledger> ManagedLedger::create_ledger() {
    auto ledger = bookkeeper_.create_ledger(config_.ensemble_size, config_.ack_quorum);
    current_id_ = ledger->id();
    ledger_ids_.push_back(current_id_);
    local_[current_id_] = ledger;
    return ledger;
}

Position ManagedLedger::append(const std::string& payload, i64 now_ms) {
    (void)now_ms;
    if (current_id_ < 0 || local_.find(current_id_) == local_.end() ||
        local_[current_id_]->entry_count() >= config_.max_entries_per_ledger) {
        if (current_id_ >= 0) {
            auto it = local_.find(current_id_);
            if (it != local_.end()) it->second->close();
        }
        (void)create_ledger();
    }

    auto ledger = local_[current_id_];
    const EntryId entry = static_cast<EntryId>(ledger->entry_count());
    ledger->append(payload);
    return Position{current_id_, entry};
}

std::optional<Entry> ManagedLedger::read(Position position) const {
    auto it = local_.find(position.ledger);
    if (it != local_.end()) {
        if (const auto payload = it->second->read(position.entry); payload) {
            return Entry{position, *payload, 0};
        }
    }
    if (const auto payload = tiered_.read(position.ledger, position.entry); payload) {
        return Entry{position, *payload, 0};
    }
    return std::nullopt;
}

std::vector<Entry> ManagedLedger::read_from(Position start, std::size_t count) const {
    std::vector<Entry> out;
    for (LedgerId id : ledger_ids_) {
        if (id < start.ledger) continue;
        const std::size_t total = entry_count(id);
        const EntryId begin = (id == start.ledger) ? start.entry : 0;
        for (EntryId e = begin; e < static_cast<EntryId>(total) && out.size() < count; ++e) {
            if (const auto entry = read(Position{id, e}); entry) out.push_back(*entry);
        }
        if (out.size() >= count) break;
    }
    return out;
}

Position ManagedLedger::advance(Position position) const {
    const std::size_t total = entry_count(position.ledger);
    if (position.entry + 1 < static_cast<EntryId>(total)) {
        return Position{position.ledger, position.entry + 1};
    }
    for (LedgerId id : ledger_ids_) {
        if (id > position.ledger) return Position{id, 0};
    }
    return Position{position.ledger, static_cast<EntryId>(total)};
}

Position ManagedLedger::last_position() const {
    if (ledger_ids_.empty()) return Position{0, 0};
    const LedgerId id = ledger_ids_.back();
    const std::size_t total = entry_count(id);
    if (total == 0) return Position{id, 0};
    return Position{id, static_cast<EntryId>(total) - 1};
}

std::size_t ManagedLedger::ledger_count() const { return ledger_ids_.size(); }

std::size_t ManagedLedger::local_ledger_count() const { return local_.size(); }

LedgerId ManagedLedger::current_ledger_id() const { return current_id_; }

std::size_t ManagedLedger::offload_closed() {
    std::size_t count = 0;
    for (LedgerId id : ledger_ids_) {
        if (id == current_id_) continue;
        auto it = local_.find(id);
        if (it == local_.end()) continue;
        tiered_.offload(*it->second);
        local_.erase(it);
        ++count;
    }
    return count;
}

std::size_t ManagedLedger::entry_count(LedgerId ledger) const {
    auto it = local_.find(ledger);
    if (it != local_.end()) return it->second->entry_count();
    return tiered_.entry_count(ledger);
}

}  // namespace archdesign
