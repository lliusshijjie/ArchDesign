// managed_ledger.hpp
//
// ManagedLedger：Pulsar topic 的“逻辑日志”，由多个 BookKeeper ledger 组成。
// 当前 ledger 写满就 roll；关闭的 ledger 可以 offload 到 tiered storage。
// 对消费者暴露的是连续的 Position(ledger, entry)。

#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "common.hpp"
#include "ledger.hpp"
#include "tiered_storage.hpp"

namespace archdesign {

struct ManagedConfig {
    std::size_t max_entries_per_ledger = 4;
    int ensemble_size = 3;
    int ack_quorum = 2;
};

class ManagedLedger {
public:
    ManagedLedger(BookKeeper& bookkeeper, TieredStorage& tiered, ManagedConfig config = {});

    Position append(const std::string& payload, i64 now_ms);
    std::optional<Entry> read(Position position) const;
    std::vector<Entry> read_from(Position start, std::size_t count) const;
    Position advance(Position position) const;

    Position last_position() const;
    std::size_t ledger_count() const;
    std::size_t local_ledger_count() const;
    LedgerId current_ledger_id() const;
    std::size_t offload_closed();

private:
    std::size_t entry_count(LedgerId ledger) const;
    std::shared_ptr<Ledger> create_ledger();

    BookKeeper& bookkeeper_;
    TieredStorage& tiered_;
    ManagedConfig config_;
    std::map<LedgerId, std::shared_ptr<Ledger>> local_;
    std::vector<LedgerId> ledger_ids_;
    LedgerId current_id_ = -1;
};

}  // namespace archdesign
