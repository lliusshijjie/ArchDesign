#include "group.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace archdesign {

ConsumerGroup::ConsumerGroup(std::string name, Id start)
    : name_(std::move(name)), last_delivered_(start) {}

const std::string& ConsumerGroup::name() const { return name_; }

Id ConsumerGroup::last_delivered_id() const { return last_delivered_; }

std::uint64_t ConsumerGroup::entries_read() const { return entries_read_; }

std::size_t ConsumerGroup::pel_size() const { return pel_.size(); }

std::size_t ConsumerGroup::lag(const Stream& stream) const {
    return stream.after(last_delivered_, std::numeric_limits<std::size_t>::max()).size();
}

ConsumerGroup::ConsumerState& ConsumerGroup::consumer(const std::string& name, i64 now_ms) {
    ConsumerState& state = consumers_[name];
    state.seen_time_ms = now_ms;
    return state;
}

void ConsumerGroup::add_pending(const Entry& entry, const std::string& consumer,
                                i64 now_ms, std::uint64_t delivery_count) {
    PendingEntry pending{entry.id, consumer, now_ms, delivery_count};
    pel_[entry.id] = pending;
    consumers_[consumer].pending.insert(entry.id);
}

bool ConsumerGroup::remove_pending(Id id) {
    auto it = pel_.find(id);
    if (it == pel_.end()) return false;
    auto cit = consumers_.find(it->second.consumer);
    if (cit != consumers_.end()) cit->second.pending.erase(id);
    pel_.erase(it);
    return true;
}

std::vector<Entry> ConsumerGroup::read_new(Stream& stream, const std::string& consumer_name,
                                           std::size_t count, i64 now_ms, bool noack) {
    ConsumerState& c = consumer(consumer_name, now_ms);
    c.active_time_ms = now_ms;
    const std::vector<Entry> entries = stream.after(last_delivered_, count);
    for (const Entry& entry : entries) {
        last_delivered_ = entry.id;
        ++entries_read_;
        if (!noack) add_pending(entry, consumer_name, now_ms);
    }
    return entries;
}

std::vector<Entry> ConsumerGroup::read_pending(Stream& stream, const std::string& consumer_name,
                                               std::size_t count, i64 now_ms) {
    std::vector<Entry> out;
    auto cit = consumers_.find(consumer_name);
    if (cit == consumers_.end()) return out;

    for (Id id : cit->second.pending) {
        if (out.size() == count) break;
        const auto entry = stream.find(id);
        if (!entry) continue;
        out.push_back(*entry);
        auto pit = pel_.find(id);
        if (pit != pel_.end()) {
            pit->second.delivery_time_ms = now_ms;
            ++pit->second.delivery_count;
        }
    }
    return out;
}

std::size_t ConsumerGroup::ack(const std::vector<Id>& ids) {
    std::size_t count = 0;
    for (Id id : ids) {
        if (remove_pending(id)) ++count;
    }
    return count;
}

PendingSummary ConsumerGroup::pending_summary() const {
    PendingSummary summary;
    summary.count = pel_.size();
    if (!pel_.empty()) {
        summary.min_id = pel_.begin()->first;
        summary.max_id = pel_.rbegin()->first;
    }
    for (const auto& [name, state] : consumers_) {
        if (!state.pending.empty()) summary.consumers[name] = state.pending.size();
    }
    return summary;
}

std::vector<PendingEntry> ConsumerGroup::pending_range(Id start, Id end, std::size_t count,
                                                       const std::string& consumer_name,
                                                       i64 min_idle_ms, i64 now_ms) const {
    std::vector<PendingEntry> out;
    for (auto it = pel_.lower_bound(start); it != pel_.end() && count > 0; ++it) {
        if (end < it->first) break;
        if (!consumer_name.empty() && it->second.consumer != consumer_name) continue;
        if (min_idle_ms > 0 && now_ms - it->second.delivery_time_ms < min_idle_ms) continue;
        out.push_back(it->second);
        --count;
    }
    return out;
}

ClaimResult ConsumerGroup::autoclaim(Stream& stream, const std::string& consumer_name,
                                     i64 min_idle_ms, Id start, std::size_t count,
                                     i64 now_ms, bool justid) {
    ClaimResult result;
    ConsumerState& target = consumer(consumer_name, now_ms);
    std::size_t processed = 0;
    auto it = pel_.lower_bound(start);

    while (it != pel_.end() && processed < count) {
        const Id id = it->first;
        const auto entry = stream.find(id);
        auto current = it++;
        if (!entry) {
            // 流项已被 XDEL；XAUTOCLAIM 顺手把 PEL 里的僵尸清掉。
            result.deleted.push_back(id);
            if (current->second.consumer != consumer_name) {
                auto cit = consumers_.find(current->second.consumer);
                if (cit != consumers_.end()) cit->second.pending.erase(id);
            }
            pel_.erase(current);
            ++processed;
            continue;
        }
        if (min_idle_ms > 0 && now_ms - current->second.delivery_time_ms < min_idle_ms) {
            continue;
        }
        if (current->second.consumer != consumer_name) {
            auto old = consumers_.find(current->second.consumer);
            if (old != consumers_.end()) old->second.pending.erase(id);
        }
        current->second.consumer = consumer_name;
        current->second.delivery_time_ms = now_ms;
        if (!justid) ++current->second.delivery_count;
        target.pending.insert(id);
        target.active_time_ms = now_ms;
        result.claimed.emplace_back(*entry, current->second);
        ++processed;
    }

    if (it == pel_.end()) {
        result.next = Id{0, 0};
    } else {
        result.next = it->first;
    }
    return result;
}

std::vector<std::pair<Entry, PendingEntry>> ConsumerGroup::claim(
    Stream& stream, const std::string& consumer_name, i64 min_idle_ms,
    const std::vector<Id>& ids, i64 now_ms, bool justid, bool force) {
    std::vector<std::pair<Entry, PendingEntry>> out;
    ConsumerState& target = consumer(consumer_name, now_ms);

    for (Id id : ids) {
        auto pit = pel_.find(id);
        const auto entry = stream.find(id);
        if (!entry) continue;  // XCLAIM 不会为已删除的流项创建新的 pending
        if (pit == pel_.end()) {
            if (!force || !entry) continue;
            add_pending(*entry, consumer_name, now_ms, 1);
            pit = pel_.find(id);
        }
        if (min_idle_ms > 0 && now_ms - pit->second.delivery_time_ms < min_idle_ms) continue;
        if (pit->second.consumer != consumer_name) {
            auto old = consumers_.find(pit->second.consumer);
            if (old != consumers_.end()) old->second.pending.erase(id);
        }
        pit->second.consumer = consumer_name;
        pit->second.delivery_time_ms = now_ms;
        if (!justid) ++pit->second.delivery_count;
        target.pending.insert(id);
        target.active_time_ms = now_ms;
        out.emplace_back(*entry, pit->second);
    }
    return out;
}

void ConsumerGroup::create_consumer(const std::string& name, i64 now_ms) {
    consumer(name, now_ms);
}

bool ConsumerGroup::delete_consumer(const std::string& name) {
    auto it = consumers_.find(name);
    if (it == consumers_.end()) return false;
    for (Id id : it->second.pending) pel_.erase(id);
    consumers_.erase(it);
    return true;
}

std::vector<ConsumerInfo> ConsumerGroup::consumers() const {
    std::vector<ConsumerInfo> out;
    out.reserve(consumers_.size());
    for (const auto& [name, state] : consumers_) {
        out.push_back(ConsumerInfo{name, state.seen_time_ms, state.active_time_ms,
                                   state.pending.size()});
    }
    return out;
}

}  // namespace archdesign
