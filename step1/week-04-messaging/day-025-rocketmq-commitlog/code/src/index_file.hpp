// index_file.hpp
//
// IndexFile 的简化模型：key -> [commitlog offset]。
// 真实 RocketMQ 用 hash slot + 链表 + 时间戳，支持按 key/时间查消息。

#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <vector>

#include "common.hpp"

namespace archdesign {

class IndexFile {
public:
    void add(const std::string& key, Offset commitlog_offset);
    std::vector<Offset> lookup(const std::string& key) const;
    std::size_t size() const;
    void clear();

private:
    std::map<std::string, std::vector<Offset>> index_;
};

}  // namespace archdesign
