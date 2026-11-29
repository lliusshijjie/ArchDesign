// broker.hpp
//
// 把 Stream 和 ConsumerGroup 组合成一个可操作的“Mini Streams”门面。
// 方法名对应 Redis 命令：xadd / xreadgroup / xack / xpending / xclaim / xautoclaim。

#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "common.hpp"
#include "group.hpp"
#include "stream.hpp"

namespace archdesign {

struct GroupInfo {
    std::string name;
    Id last_delivered;
    std::size_t consumers = 0;
    std::size_t pending = 0;
    std::size_t lag = 0;
};

class Broker {
public:
    Id xadd(std::vector<Field> fields, std::optional<Id> id, std::size_t maxlen,
            i64 now_ms);
    std::vector<Entry> xrange(Id start, Id end, std::size_t count) const;
    std::vector<Entry> xread(Id after, std::size_t count) const;
    bool xdel(Id id);
    std::size_t xtrim_maxlen(std::size_t maxlen);
    std::size_t xtrim_minid(Id min_id);

    ConsumerGroup& create_group(const std::string& name, Id start);
    bool destroy_group(const std::string& name);
    ConsumerGroup& group(const std::string& name);
    const ConsumerGroup& group(const std::string& name) const;

    std::vector<Entry> xreadgroup(const std::string& group_name,
                                  const std::string& consumer,
                                  std::size_t count, i64 now_ms, bool noack);
    std::vector<Entry> xreadgroup_pending(const std::string& group_name,
                                          const std::string& consumer,
                                          std::size_t count, i64 now_ms);
    std::size_t xack(const std::string& group_name, const std::vector<Id>& ids);
    PendingSummary xpending(const std::string& group_name) const;
    std::vector<PendingEntry> xpending_range(const std::string& group_name, Id start,
                                             Id end, std::size_t count,
                                             const std::string& consumer,
                                             i64 min_idle_ms, i64 now_ms) const;
    ClaimResult xautoclaim(const std::string& group_name, const std::string& consumer,
                           i64 min_idle_ms, Id start, std::size_t count,
                           i64 now_ms, bool justid);
    std::vector<std::pair<Entry, PendingEntry>> xclaim(
        const std::string& group_name, const std::string& consumer,
        i64 min_idle_ms, const std::vector<Id>& ids, i64 now_ms,
        bool justid, bool force);

    std::vector<GroupInfo> xinfo_groups() const;
    const Stream& stream() const;
    Stream& stream();
    std::vector<std::string> group_names() const;

private:
    Stream stream_;
    std::map<std::string, ConsumerGroup> groups_;
};

}  // namespace archdesign
