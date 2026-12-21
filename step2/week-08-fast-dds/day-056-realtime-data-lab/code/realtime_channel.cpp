#include "realtime_channel.hpp"

RealtimeDataChannel::RealtimeDataChannel(std::size_t pool_capacity,
                                         int64_t deadline_ms,
                                         int64_t lease_ms)
    : pool_(pool_capacity), watchdog_(deadline_ms, lease_ms, 0)
{
}

void RealtimeDataChannel::registerPublisher(const DiscoveryRecord& pub)
{
    discovery_.setPublisher(pub);
}

bool RealtimeDataChannel::registerSubscriber(const DiscoveryRecord& sub)
{
    sub_queues_[sub.id] = {};
    return discovery_.addSubscriber(sub);
}

const RealtimeFrame* RealtimeDataChannel::publishFrame(int64_t seq,
                                                       int64_t now_ms,
                                                       const std::string& payload)
{
    if (!discovery_.hasPublisher()) {
        return nullptr;
    }
    const auto slot_opt = pool_.loanForWrite();
    if (!slot_opt.has_value()) {
        return nullptr;
    }
    const std::size_t slot_idx = *slot_opt;
    RealtimeFrame* slot = pool_.mutableSlot(slot_idx);
    slot->seq = seq;
    slot->timestamp_ms = now_ms;
    slot->payload = payload;

    const auto targets = discovery_.matchedSubscriberIds();
    pool_.publish(slot_idx, targets.size());
    for (const auto& sub_id : targets) {
        sub_queues_[sub_id].push_back(slot_idx);
    }

    watchdog_.onSamplePublished(now_ms);
    ++frames_published_;
    return pool_.constSlot(slot_idx);
}

std::optional<LabLoanHandle> RealtimeDataChannel::takeLoan(const std::string& sub_id)
{
    auto it = sub_queues_.find(sub_id);
    if (it == sub_queues_.end() || it->second.empty()) {
        return std::nullopt;
    }
    const std::size_t slot_idx = it->second.front();
    it->second.pop_front();
    return LabLoanHandle{slot_idx, pool_.constSlot(slot_idx)};
}

void RealtimeDataChannel::returnLoan(const LabLoanHandle& handle)
{
    pool_.returnFromReader(handle.slot_index);
}

void RealtimeDataChannel::sendHeartbeat(int64_t now_ms)
{
    watchdog_.onHeartbeat(now_ms);
}

void RealtimeDataChannel::crashPublisher()
{
    discovery_.removePublisher();
}

void RealtimeDataChannel::advanceTime(int64_t now_ms)
{
    watchdog_.advanceTo(now_ms);
    if (watchdog_.notAliveCount() > 0 && discovery_.hasPublisher()) {
        discovery_.removePublisher();
    }
}

bool RealtimeDataChannel::isSubscriberMatched(const std::string& sub_id) const
{
    return discovery_.isMatched(sub_id);
}

std::size_t RealtimeDataChannel::freeSlots() const
{
    return pool_.freeSlots();
}

RealtimeMetrics RealtimeDataChannel::metrics() const
{
    return RealtimeMetrics{
        discovery_.matchedSubscriberIds().size(),
        discovery_.qosRejectionCount(),
        frames_published_,
        0,  // Zero-copy shared slot delivery.
        pool_.exhaustionCount(),
        watchdog_.deadlineMissed(),
        watchdog_.aliveCount(),
        watchdog_.notAliveCount(),
    };
}
