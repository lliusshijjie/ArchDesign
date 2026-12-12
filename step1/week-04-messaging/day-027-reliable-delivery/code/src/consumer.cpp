#include "consumer.hpp"

#include <stdexcept>

namespace archdesign {

Consumer::Consumer(Store& store, Broker& broker, int max_retries)
    : store_(store), broker_(broker), max_retries_(max_retries) {}

ProcessStatus Consumer::process_next() {
    const auto message = broker_.poll();
    if (!message) return ProcessStatus::NoMessage;

    if (fail_next_ > 0 || fail_ids_.count(message->id) != 0) {
        if (fail_next_ > 0) --fail_next_;
        ++attempts_[message->id];
        if (attempts_[message->id] > max_retries_) {
            (void)broker_.dead_letter(message->id);
            ++dead_letters_;
            return ProcessStatus::DeadLettered;
        }
        ++retries_;
        return ProcessStatus::Retry;
    }

    try {
        const int amount = std::stoi(message->payload);
        const bool applied = store_.apply(message->key, message->id, amount);
        if (crash_after_apply_) {
            crash_after_apply_ = false;
            ++retries_;
            return ProcessStatus::Retry;  // 模拟 apply 后、ack 前崩溃
        }
        (void)broker_.ack(message->id);
        if (applied) {
            ++processed_;
            return ProcessStatus::Processed;
        }
        ++duplicates_;
        return ProcessStatus::Duplicate;
    } catch (const std::exception&) {
        ++attempts_[message->id];
        if (attempts_[message->id] > max_retries_) {
            (void)broker_.dead_letter(message->id);
            ++dead_letters_;
            return ProcessStatus::DeadLettered;
        }
        ++retries_;
        return ProcessStatus::Retry;
    }
}

void Consumer::fail_next() { ++fail_next_; }

void Consumer::fail_always(const std::string& message_id) { fail_ids_.insert(message_id); }

void Consumer::crash_after_next_apply() { crash_after_apply_ = true; }

u64 Consumer::processed() const { return processed_; }

u64 Consumer::duplicates() const { return duplicates_; }

u64 Consumer::retries() const { return retries_; }

u64 Consumer::dead_letters() const { return dead_letters_; }

}  // namespace archdesign
