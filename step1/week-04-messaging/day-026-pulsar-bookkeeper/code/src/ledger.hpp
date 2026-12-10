// ledger.hpp
//
// BookKeeper ledger：一段只追加的 entry 序列，复制到 ensemble 的多个 bookie。
// 写成功要求至少 ack quorum 个 bookie 写入；读可以从任意副本回退。

#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "bookie.hpp"
#include "common.hpp"

namespace archdesign {

class Ledger {
public:
    Ledger(LedgerId id, std::vector<std::shared_ptr<Bookie>> ensemble, int ack_quorum);

    void append(const std::string& payload);
    std::optional<std::string> read(EntryId entry) const;

    LedgerId id() const;
    std::size_t entry_count() const;
    bool closed() const;
    void close();

private:
    LedgerId id_;
    std::vector<std::shared_ptr<Bookie>> ensemble_;
    int ack_quorum_;
    std::size_t entries_ = 0;
    bool closed_ = false;
};

class BookKeeper {
public:
    explicit BookKeeper(int bookie_count = 3);

    std::shared_ptr<Ledger> create_ledger(int ensemble_size = 3, int ack_quorum = 2);
    std::shared_ptr<Bookie> bookie(std::size_t index);
    std::size_t bookie_count() const;

private:
    std::vector<std::shared_ptr<Bookie>> bookies_;
    LedgerId next_ledger_ = 0;
};

}  // namespace archdesign
