// tiered_storage.hpp
//
// 分层存储：把关闭的 ledger 复制到对象存储，之后本地删除也能读。

#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "common.hpp"

namespace archdesign {

class Ledger;

class TieredStorage {
public:
    void offload(const Ledger& ledger);
    std::optional<std::string> read(LedgerId ledger, EntryId entry) const;

    std::size_t ledger_count() const;
    std::size_t entry_count(LedgerId ledger) const;
    u64 bytes() const;
    bool has(LedgerId ledger) const;

private:
    std::map<LedgerId, std::vector<std::string>> objects_;
    u64 bytes_ = 0;
};

}  // namespace archdesign
