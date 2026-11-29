// stream.hpp
//
// 追加日志：按 ID 有序保存 Entry；XADD 只允许更大的 ID；
// XDEL 只删日志项，不动 consumer group 的 PEL（这是本课的关键边界）。

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "common.hpp"
#include "entry.hpp"

namespace archdesign {

class Stream {
public:
    Id add(std::vector<Field> fields, std::optional<Id> explicit_id,
           std::size_t maxlen, i64 now_ms);

    std::vector<Entry> range(Id start, Id end, std::size_t count) const;
    std::vector<Entry> after(Id id, std::size_t count) const;
    std::optional<Entry> find(Id id) const;

    bool del(Id id);
    std::size_t trim_maxlen(std::size_t maxlen);
    std::size_t trim_minid(Id min_id);

    std::size_t size() const;
    Id last_id() const;
    Id first_id() const;
    std::uint64_t entries_added() const;

private:
    std::vector<Entry> entries_;
    Id last_id_;
    std::uint64_t entries_added_ = 0;
};

}  // namespace archdesign
