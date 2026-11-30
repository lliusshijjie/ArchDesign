// database.hpp
//
// 模拟慢 DB：可注入延迟和失败，统计真实查询次数。
// 单飞测试需要多线程同时 miss，所以 get/set 都是线程安全的。

#pragma once

#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common.hpp"

namespace archdesign {

class Database {
public:
    std::optional<std::string> get(const std::string& key);

    void set(const std::string& key, std::string value);
    bool del(const std::string& key);
    bool contains(const std::string& key) const;
    std::vector<std::string> keys() const;
    std::size_t size() const;

    void set_latency_ms(int ms);
    void set_fail(bool fail);
    void reset_stats();

    u64 gets() const;
    u64 sets() const;
    u64 deletes() const;

private:
    mutable std::mutex mu_;
    std::map<std::string, std::string> data_;
    int latency_ms_ = 0;
    bool fail_ = false;
    u64 gets_ = 0;
    u64 sets_ = 0;
    u64 deletes_ = 0;
};

}  // namespace archdesign
