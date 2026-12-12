// consumer.hpp
//
// 至少一次 consumer：poll -> 业务 apply（inbox 去重）-> ack。
// 失败/模拟崩溃时不 ack，消息会再次 poll；重复由 Store 的 inbox 收敛。

#pragma once

#include <cstddef>
#include <map>
#include <set>
#include <string>

#include "broker.hpp"
#include "store.hpp"

namespace archdesign {

enum class ProcessStatus {
    NoMessage,
    Processed,
    Duplicate,
    Retry,
    DeadLettered
};

class Consumer {
public:
    Consumer(Store& store, Broker& broker, int max_retries = 2);

    ProcessStatus process_next();

    void fail_next();
    void fail_always(const std::string& message_id);
    void crash_after_next_apply();

    u64 processed() const;
    u64 duplicates() const;
    u64 retries() const;
    u64 dead_letters() const;

private:
    Store& store_;
    Broker& broker_;
    int max_retries_;
    int fail_next_ = 0;
    bool crash_after_apply_ = false;
    std::set<std::string> fail_ids_;
    std::map<std::string, int> attempts_;
    u64 processed_ = 0;
    u64 duplicates_ = 0;
    u64 retries_ = 0;
    u64 dead_letters_ = 0;
};

}  // namespace archdesign
