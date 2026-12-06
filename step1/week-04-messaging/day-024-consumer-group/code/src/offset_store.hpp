// offset_store.hpp
//
// 模拟 __consumer_offsets：按 (group, partition) 保存已提交 offset。
// 真实 Kafka 用 compacted topic 存 key=group/topic/partition、value=offset/metadata。

#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <utility>

#include "common.hpp"

namespace archdesign {

enum class ResetPolicy {
    None,      // 没有 committed offset 就返回 nullopt
    Earliest,  // 从 0 开始
    Latest     // 从 log end 开始
};

class OffsetStore {
public:
    void set_log_end(Partition partition, Offset end);
    void commit(const std::string& group, const std::string& member, Generation generation,
                const std::map<Partition, Offset>& offsets);

    std::optional<Offset> fetch(const std::string& group, Partition partition) const;
    std::optional<Offset> fetch_or_reset(const std::string& group, Partition partition,
                                         ResetPolicy policy) const;
    Generation committed_generation(const std::string& group, Partition partition) const;
    std::size_t committed_count() const;

private:
    struct Commit {
        Offset offset = 0;
        Generation generation = 0;
        std::string member;
    };

    std::map<Partition, Offset> log_end_;
    std::map<std::pair<std::string, Partition>, Commit> commits_;
};

}  // namespace archdesign
