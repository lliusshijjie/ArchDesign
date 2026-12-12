// broker.hpp
//
// 模拟“至少一次”的消息队列：publish 入队，poll 取队首，ack 才删除。
// 不 ack 的消息会一直留在队首（或超时重投），因此重复是常态。

#pragma once

#include <cstddef>
#include <deque>
#include <optional>
#include <string>
#include <vector>

#include "common.hpp"

namespace archdesign {

class Broker {
public:
    void publish(Message message);
    std::optional<Message> poll() const;
    bool ack(const std::string& message_id);
    bool dead_letter(const std::string& message_id);

    std::size_t pending() const;
    std::size_t acked() const;
    const std::vector<Message>& dead_letters() const;

private:
    std::deque<Message> queue_;
    std::vector<Message> dead_letters_;
    std::size_t acked_ = 0;
};

}  // namespace archdesign
