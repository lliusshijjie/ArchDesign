// bookie.hpp
//
// Bookie 是实际存 ledger 的存储节点。一个 ledger 会复制到 ensemble 里的多个 bookie；
// bookie 可以故障，读时从其他副本回退。

#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "common.hpp"

namespace archdesign {

class Bookie {
public:
    bool append(LedgerId ledger, EntryId entry, const std::string& payload);
    std::optional<std::string> read(LedgerId ledger, EntryId entry) const;

    bool has_ledger(LedgerId ledger) const;
    std::size_t entry_count(LedgerId ledger) const;
    void set_alive(bool alive);
    bool alive() const;

private:
    bool alive_ = true;
    std::map<LedgerId, std::vector<std::string>> ledgers_;
};

}  // namespace archdesign
