#include "broker.hpp"

#include <stdexcept>
#include <utility>

namespace archdesign {

Id Broker::xadd(std::vector<Field> fields, std::optional<Id> id, std::size_t maxlen,
                i64 now_ms) {
    return stream_.add(std::move(fields), id, maxlen, now_ms);
}

std::vector<Entry> Broker::xrange(Id start, Id end, std::size_t count) const {
    return stream_.range(start, end, count);
}

std::vector<Entry> Broker::xread(Id after, std::size_t count) const {
    return stream_.after(after, count);
}

bool Broker::xdel(Id id) { return stream_.del(id); }

std::size_t Broker::xtrim_maxlen(std::size_t maxlen) { return stream_.trim_maxlen(maxlen); }

std::size_t Broker::xtrim_minid(Id min_id) { return stream_.trim_minid(min_id); }

ConsumerGroup& Broker::create_group(const std::string& name, Id start) {
    auto [it, inserted] = groups_.try_emplace(name, name, start);
    if (!inserted) throw std::runtime_error("group already exists: " + name);
    return it->second;
}

bool Broker::destroy_group(const std::string& name) { return groups_.erase(name) != 0; }

ConsumerGroup& Broker::group(const std::string& name) {
    auto it = groups_.find(name);
    if (it == groups_.end()) throw std::runtime_error("no such group: " + name);
    return it->second;
}

const ConsumerGroup& Broker::group(const std::string& name) const {
    auto it = groups_.find(name);
    if (it == groups_.end()) throw std::runtime_error("no such group: " + name);
    return it->second;
}

std::vector<Entry> Broker::xreadgroup(const std::string& group_name,
                                      const std::string& consumer,
                                      std::size_t count, i64 now_ms, bool noack) {
    return group(group_name).read_new(stream_, consumer, count, now_ms, noack);
}

std::vector<Entry> Broker::xreadgroup_pending(const std::string& group_name,
                                              const std::string& consumer,
                                              std::size_t count, i64 now_ms) {
    return group(group_name).read_pending(stream_, consumer, count, now_ms);
}

std::size_t Broker::xack(const std::string& group_name, const std::vector<Id>& ids) {
    return group(group_name).ack(ids);
}

PendingSummary Broker::xpending(const std::string& group_name) const {
    return group(group_name).pending_summary();
}

std::vector<PendingEntry> Broker::xpending_range(const std::string& group_name, Id start,
                                                 Id end, std::size_t count,
                                                 const std::string& consumer,
                                                 i64 min_idle_ms, i64 now_ms) const {
    return group(group_name).pending_range(start, end, count, consumer, min_idle_ms, now_ms);
}

ClaimResult Broker::xautoclaim(const std::string& group_name, const std::string& consumer,
                               i64 min_idle_ms, Id start, std::size_t count,
                               i64 now_ms, bool justid) {
    return group(group_name).autoclaim(stream_, consumer, min_idle_ms, start, count, now_ms,
                                       justid);
}

std::vector<std::pair<Entry, PendingEntry>> Broker::xclaim(
    const std::string& group_name, const std::string& consumer, i64 min_idle_ms,
    const std::vector<Id>& ids, i64 now_ms, bool justid, bool force) {
    return group(group_name).claim(stream_, consumer, min_idle_ms, ids, now_ms, justid,
                                   force);
}

std::vector<GroupInfo> Broker::xinfo_groups() const {
    std::vector<GroupInfo> out;
    for (const auto& [name, group] : groups_) {
        out.push_back(GroupInfo{name, group.last_delivered_id(), group.consumers().size(),
                                group.pel_size(), group.lag(stream_)});
    }
    return out;
}

const Stream& Broker::stream() const { return stream_; }

Stream& Broker::stream() { return stream_; }

std::vector<std::string> Broker::group_names() const {
    std::vector<std::string> out;
    for (const auto& [name, group] : groups_) {
        (void)group;
        out.push_back(name);
    }
    return out;
}

}  // namespace archdesign
