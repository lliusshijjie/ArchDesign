#include "broker.hpp"

#include <utility>

namespace archdesign {

void Broker::publish(Message message) { queue_.push_back(std::move(message)); }

std::optional<Message> Broker::poll() const {
    if (queue_.empty()) return std::nullopt;
    return queue_.front();
}

bool Broker::ack(const std::string& message_id) {
    if (queue_.empty() || queue_.front().id != message_id) return false;
    queue_.pop_front();
    ++acked_;
    return true;
}

bool Broker::dead_letter(const std::string& message_id) {
    if (queue_.empty() || queue_.front().id != message_id) return false;
    dead_letters_.push_back(queue_.front());
    queue_.pop_front();
    ++acked_;
    return true;
}

std::size_t Broker::pending() const { return queue_.size(); }

std::size_t Broker::acked() const { return acked_; }

const std::vector<Message>& Broker::dead_letters() const { return dead_letters_; }

}  // namespace archdesign
