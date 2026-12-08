// commit_log.hpp
//
// CommitLog：所有 topic/queue 共享的顺序追加日志。
// 每条消息的 commitlog_offset 是它在日志里的物理位置（本课用记录下标模拟）。

#pragma once

#include <cstddef>
#include <optional>
#include <vector>

#include "common.hpp"

namespace archdesign {

class CommitLog {
public:
    Offset append(Message message);
    std::optional<Message> read(Offset offset) const;
    std::vector<Message> read_range(Offset start, std::size_t count) const;

    std::size_t size() const;
    u64 bytes() const;
    Offset last_offset() const;
    const std::vector<Message>& messages() const;
    std::vector<Message>& messages();
    Message& at(Offset offset);

private:
    std::vector<Message> messages_;
    u64 bytes_ = 0;
};

}  // namespace archdesign
