// group.hpp
//
// Consumer group：last_delivered_id + 全局 PEL + 每个 consumer 的本地 PEL。
//
// PEL（Pending Entries List）= 已投递但未 XACK 的消息。
// delivery_count / delivery_time 是 XAUTOCLAIM 判断“谁该接手”的依据。

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "common.hpp"
#include "entry.hpp"
#include "stream.hpp"

namespace archdesign {

struct PendingEntry {
    Id id;
    std::string consumer;
    i64 delivery_time_ms = 0;
    std::uint64_t delivery_count = 0;
};

struct ConsumerInfo {
    std::string name;
    i64 seen_time_ms = 0;
    i64 active_time_ms = 0;
    std::size_t pending = 0;
};

struct PendingSummary {
    std::size_t count = 0;
    std::optional<Id> min_id;
    std::optional<Id> max_id;
    std::map<std::string, std::size_t> consumers;
};

struct ClaimResult {
    std::vector<std::pair<Entry, PendingEntry>> claimed;
    std::vector<Id> deleted;  // XAUTOCLAIM 发现流项已被 XDEL，顺手从 PEL 清掉
    Id next{0, 0};            // 下一次 XAUTOCLAIM 的 cursor
};

class ConsumerGroup {
public:
    ConsumerGroup(std::string name, Id start);

    const std::string& name() const;
    Id last_delivered_id() const;
    std::uint64_t entries_read() const;
    std::size_t pel_size() const;
    std::size_t lag(const Stream& stream) const;

    std::vector<Entry> read_new(Stream& stream, const std::string& consumer,
                                std::size_t count, i64 now_ms, bool noack);
    std::vector<Entry> read_pending(Stream& stream, const std::string& consumer,
                                    std::size_t count, i64 now_ms);
    std::size_t ack(const std::vector<Id>& ids);

    PendingSummary pending_summary() const;
    std::vector<PendingEntry> pending_range(Id start, Id end, std::size_t count,
                                            const std::string& consumer,
                                            i64 min_idle_ms, i64 now_ms) const;

    ClaimResult autoclaim(Stream& stream, const std::string& consumer,
                          i64 min_idle_ms, Id start, std::size_t count,
                          i64 now_ms, bool justid);
    std::vector<std::pair<Entry, PendingEntry>> claim(
        Stream& stream, const std::string& consumer, i64 min_idle_ms,
        const std::vector<Id>& ids, i64 now_ms, bool justid, bool force);

    void create_consumer(const std::string& name, i64 now_ms);
    bool delete_consumer(const std::string& name);
    std::vector<ConsumerInfo> consumers() const;

private:
    struct ConsumerState {
        i64 seen_time_ms = 0;
        i64 active_time_ms = 0;
        std::set<Id> pending;
    };

    ConsumerState& consumer(const std::string& name, i64 now_ms);
    bool remove_pending(Id id);
    void add_pending(const Entry& entry, const std::string& consumer, i64 now_ms,
                     std::uint64_t delivery_count = 1);

    std::string name_;
    Id last_delivered_;
    std::uint64_t entries_read_ = 0;
    std::map<Id, PendingEntry> pel_;
    std::map<std::string, ConsumerState> consumers_;
};

}  // namespace archdesign
