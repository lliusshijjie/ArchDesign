#include "commit_log.hpp"

#include <utility>

namespace archdesign {

Offset CommitLog::append(Message message) {
    const Offset offset = static_cast<Offset>(messages_.size());
    message.commitlog_offset = offset;
    message.size = message_size(message);
    bytes_ += message.size;
    messages_.push_back(std::move(message));
    return offset;
}

std::optional<Message> CommitLog::read(Offset offset) const {
    if (offset < 0 || static_cast<std::size_t>(offset) >= messages_.size()) return std::nullopt;
    return messages_[static_cast<std::size_t>(offset)];
}

std::vector<Message> CommitLog::read_range(Offset start, std::size_t count) const {
    std::vector<Message> out;
    if (start < 0 || static_cast<std::size_t>(start) >= messages_.size()) return out;
    const std::size_t begin = static_cast<std::size_t>(start);
    for (std::size_t i = begin; i < messages_.size() && out.size() < count; ++i) {
        out.push_back(messages_[i]);
    }
    return out;
}

std::size_t CommitLog::size() const { return messages_.size(); }

u64 CommitLog::bytes() const { return bytes_; }

Offset CommitLog::last_offset() const {
    return messages_.empty() ? -1 : static_cast<Offset>(messages_.size()) - 1;
}

const std::vector<Message>& CommitLog::messages() const { return messages_; }

std::vector<Message>& CommitLog::messages() { return messages_; }

Message& CommitLog::at(Offset offset) {
    return messages_.at(static_cast<std::size_t>(offset));
}

}  // namespace archdesign
