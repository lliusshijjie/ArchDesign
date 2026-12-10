#include "broker.hpp"

#include <stdexcept>
#include <utility>

namespace archdesign {

std::vector<Entry> Cursor::receive(ManagedLedger& ledger, std::size_t count) {
    auto entries = ledger.read_from(next_, count);
    if (entries.empty()) return entries;
    for (const Entry& entry : entries) pending_.push_back(entry.position);
    next_ = ledger.advance(entries.back().position);
    return entries;
}

std::vector<Entry> Cursor::redeliver(const ManagedLedger& ledger) const {
    std::vector<Entry> out;
    for (Position position : pending_) {
        if (const auto entry = ledger.read(position); entry) out.push_back(*entry);
    }
    return out;
}

bool Cursor::ack(Position position) {
    for (auto it = pending_.begin(); it != pending_.end(); ++it) {
        if (*it == position) {
            pending_.erase(it);
            return true;
        }
    }
    return false;
}

std::size_t Cursor::pending_count() const { return pending_.size(); }

Position Cursor::next_position() const { return next_; }

Broker::Broker(int bookie_count, ManagedConfig config)
    : bookkeeper_(bookie_count), config_(config) {}

void Broker::create_topic(const std::string& name) {
    auto [it, inserted] = topics_.try_emplace(name, bookkeeper_, tiered_, config_);
    (void)it;
    if (!inserted) throw std::runtime_error("topic already exists");
}

Position Broker::publish(const std::string& topic, const std::string& payload, i64 now_ms) {
    return get_topic(topic).ledger.append(payload, now_ms);
}

std::string Broker::subscribe(const std::string& topic) {
    Topic& t = get_topic(topic);
    const std::string id = "sub-" + std::to_string(++next_cursor_);
    t.cursors[id] = Cursor{};
    return id;
}

std::vector<Entry> Broker::receive(const std::string& topic, const std::string& cursor,
                                   std::size_t count) {
    Topic& t = get_topic(topic);
    auto it = t.cursors.find(cursor);
    if (it == t.cursors.end()) throw std::runtime_error("unknown cursor");
    return it->second.receive(t.ledger, count);
}

std::vector<Entry> Broker::redeliver(const std::string& topic, const std::string& cursor) const {
    const Topic& t = get_topic(topic);
    auto it = t.cursors.find(cursor);
    if (it == t.cursors.end()) throw std::runtime_error("unknown cursor");
    return it->second.redeliver(t.ledger);
}

bool Broker::ack(const std::string& topic, const std::string& cursor, Position position) {
    Topic& t = get_topic(topic);
    auto it = t.cursors.find(cursor);
    if (it == t.cursors.end()) throw std::runtime_error("unknown cursor");
    return it->second.ack(position);
}

std::optional<Entry> Broker::read(const std::string& topic, Position position) const {
    return get_topic(topic).ledger.read(position);
}

std::vector<Entry> Broker::read_from(const std::string& topic, Position start,
                                     std::size_t count) const {
    return get_topic(topic).ledger.read_from(start, count);
}

std::size_t Broker::offload(const std::string& topic) {
    return get_topic(topic).ledger.offload_closed();
}

std::size_t Broker::ledger_count(const std::string& topic) const {
    return get_topic(topic).ledger.ledger_count();
}

std::size_t Broker::local_ledger_count(const std::string& topic) const {
    return get_topic(topic).ledger.local_ledger_count();
}

std::size_t Broker::pending_count(const std::string& topic, const std::string& cursor) const {
    const Topic& t = get_topic(topic);
    auto it = t.cursors.find(cursor);
    if (it == t.cursors.end()) throw std::runtime_error("unknown cursor");
    return it->second.pending_count();
}

BookKeeper& Broker::bookkeeper() { return bookkeeper_; }

TieredStorage& Broker::tiered() { return tiered_; }

Topic& Broker::get_topic(const std::string& name) {
    auto it = topics_.find(name);
    if (it == topics_.end()) throw std::runtime_error("unknown topic");
    return it->second;
}

const Topic& Broker::get_topic(const std::string& name) const {
    auto it = topics_.find(name);
    if (it == topics_.end()) throw std::runtime_error("unknown topic");
    return it->second;
}

}  // namespace archdesign
