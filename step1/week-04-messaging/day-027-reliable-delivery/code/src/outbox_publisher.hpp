// outbox_publisher.hpp
//
// Transactional Outbox 的发布端：读 unpublished 行 -> publish -> mark published。
// 两步之间崩溃会重复发布；这正是需要 consumer 幂等的原因。

#pragma once

#include <cstddef>
#include <stdexcept>

#include "broker.hpp"
#include "store.hpp"

namespace archdesign {

class PublisherCrash : public std::runtime_error {
public:
    PublisherCrash() : std::runtime_error("publisher crashed after publish") {}
};

class OutboxPublisher {
public:
    OutboxPublisher(Store& store, Broker& broker);

    std::size_t publish_once();
    void crash_after_next_publish();

private:
    Store& store_;
    Broker& broker_;
    bool crash_after_publish_ = false;
};

}  // namespace archdesign
