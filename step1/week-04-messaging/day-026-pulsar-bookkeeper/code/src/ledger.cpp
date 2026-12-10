#include "ledger.hpp"

#include <stdexcept>
#include <utility>

namespace archdesign {

Ledger::Ledger(LedgerId id, std::vector<std::shared_ptr<Bookie>> ensemble, int ack_quorum)
    : id_(id), ensemble_(std::move(ensemble)),
      ack_quorum_(ack_quorum <= 0 ? 1 : ack_quorum) {}

void Ledger::append(const std::string& payload) {
    int acknowledged = 0;
    for (const auto& bookie : ensemble_) {
        if (bookie->append(id_, static_cast<EntryId>(entries_), payload)) ++acknowledged;
    }
    if (acknowledged < ack_quorum_) {
        throw std::runtime_error("ledger write quorum not met");
    }
    ++entries_;
}

std::optional<std::string> Ledger::read(EntryId entry) const {
    for (const auto& bookie : ensemble_) {
        if (const auto payload = bookie->read(id_, entry); payload) return payload;
    }
    return std::nullopt;
}

LedgerId Ledger::id() const { return id_; }

std::size_t Ledger::entry_count() const { return entries_; }

bool Ledger::closed() const { return closed_; }

void Ledger::close() { closed_ = true; }

BookKeeper::BookKeeper(int bookie_count) {
    for (int i = 0; i < bookie_count; ++i) bookies_.push_back(std::make_shared<Bookie>());
}

std::shared_ptr<Ledger> BookKeeper::create_ledger(int ensemble_size, int ack_quorum) {
    if (bookies_.empty()) throw std::runtime_error("no bookies");
    if (ensemble_size <= 0) ensemble_size = 1;
    if (ensemble_size > static_cast<int>(bookies_.size())) {
        ensemble_size = static_cast<int>(bookies_.size());
    }

    std::vector<std::shared_ptr<Bookie>> ensemble;
    for (int i = 0; i < ensemble_size; ++i) {
        ensemble.push_back(bookies_[static_cast<std::size_t>((next_ledger_ + i) % bookies_.size())]);
    }
    return std::make_shared<Ledger>(next_ledger_++, std::move(ensemble), ack_quorum);
}

std::shared_ptr<Bookie> BookKeeper::bookie(std::size_t index) { return bookies_.at(index); }

std::size_t BookKeeper::bookie_count() const { return bookies_.size(); }

}  // namespace archdesign
