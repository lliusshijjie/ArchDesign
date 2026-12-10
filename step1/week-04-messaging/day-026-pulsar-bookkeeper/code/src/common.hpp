// common.hpp
//
// Pulsar/BookKeeper 的最小类型：ledger id + entry id 组成 Position。
// Position 在 managed ledger 内单调，可跨 ledger 连续读。

#pragma once

#include <cstdint>
#include <string>

namespace archdesign {

using i64 = std::int64_t;
using u64 = std::uint64_t;
using LedgerId = std::int64_t;
using EntryId = std::int64_t;

struct Position {
    LedgerId ledger = 0;
    EntryId entry = 0;
};

inline bool operator<(const Position& a, const Position& b) {
    return a.ledger < b.ledger || (a.ledger == b.ledger && a.entry < b.entry);
}

inline bool operator==(const Position& a, const Position& b) {
    return a.ledger == b.ledger && a.entry == b.entry;
}

inline bool operator!=(const Position& a, const Position& b) { return !(a == b); }

struct Entry {
    Position position;
    std::string payload;
    i64 publish_time_ms = 0;
};

}  // namespace archdesign
