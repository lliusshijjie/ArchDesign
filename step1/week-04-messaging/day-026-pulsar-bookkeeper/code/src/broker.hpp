// broker.hpp
//
// Pulsar 风格的最小编排：
//   topic -> ManagedLedger(BookKeeper ledgers) + subscriptions(cursors)
//   publish -> ledger.append；receive 推进 cursor；ack 只清 pending；
//   offload -> 关闭的 ledger 下沉到 TieredStorage，之后仍可按 Position 读。

#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "common.hpp"
#include "managed_ledger.hpp"

namespace archdesign {

class Cursor {
public:
    std::vector<Entry> receive(ManagedLedger& ledger, std::size_t count);
    std::vector<Entry> redeliver(const ManagedLedger& ledger) const;
    bool ack(Position position);

    std::size_t pending_count() const;
    Position next_position() const;

private:
    Position next_{0, 0};
    std::vector<Position> pending_;
};

struct Topic {
    Topic(BookKeeper& bookkeeper, TieredStorage& tiered, ManagedConfig config)
        : ledger(bookkeeper, tiered, config) {}

    ManagedLedger ledger;
    std::map<std::string, Cursor> cursors;
};

class Broker {
public:
    explicit Broker(int bookie_count = 3, ManagedConfig config = {});

    void create_topic(const std::string& name);
    Position publish(const std::string& topic, const std::string& payload, i64 now_ms);

    std::string subscribe(const std::string& topic);
    std::vector<Entry> receive(const std::string& topic, const std::string& cursor,
                               std::size_t count);
    std::vector<Entry> redeliver(const std::string& topic, const std::string& cursor) const;
    bool ack(const std::string& topic, const std::string& cursor, Position position);

    std::optional<Entry> read(const std::string& topic, Position position) const;
    std::vector<Entry> read_from(const std::string& topic, Position start,
                                 std::size_t count) const;

    std::size_t offload(const std::string& topic);
    std::size_t ledger_count(const std::string& topic) const;
    std::size_t local_ledger_count(const std::string& topic) const;
    std::size_t pending_count(const std::string& topic, const std::string& cursor) const;

    BookKeeper& bookkeeper();
    TieredStorage& tiered();

private:
    Topic& get_topic(const std::string& name);
    const Topic& get_topic(const std::string& name) const;

    BookKeeper bookkeeper_;
    TieredStorage tiered_;
    ManagedConfig config_;
    std::map<std::string, Topic> topics_;
    int next_cursor_ = 0;
};

}  // namespace archdesign
