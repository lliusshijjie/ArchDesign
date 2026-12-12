#include "outbox_publisher.hpp"

namespace archdesign {

OutboxPublisher::OutboxPublisher(Store& store, Broker& broker) : store_(store), broker_(broker) {}

std::size_t OutboxPublisher::publish_once() {
    std::size_t published = 0;
    for (const OutboxRow& row : store_.unpublished()) {
        broker_.publish(Message{row.id, row.aggregate_id, row.payload});
        if (crash_after_publish_) {
            crash_after_publish_ = false;
            throw PublisherCrash();
        }
        (void)store_.mark_published(row.id);
        ++published;
    }
    return published;
}

void OutboxPublisher::crash_after_next_publish() { crash_after_publish_ = true; }

}  // namespace archdesign
