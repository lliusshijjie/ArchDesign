#include "prefetch_broker.hpp"

#include <algorithm>
#include <stdexcept>

void PrefetchBroker::setChannelQos(const std::string& channel_id,
                                   size_t prefetch_count,
                                   PrefetchScope scope)
{
    auto& ch = channels_[channel_id];
    ch.prefetch_count = prefetch_count;
    ch.scope = scope;
}

void PrefetchBroker::registerConsumer(const std::string& consumer_id,
                                      const std::string& channel_id)
{
    channels_.try_emplace(channel_id);
    consumers_.push_back(ConsumerSlot{consumer_id, channel_id, {}, 0, 0, 0});
}

void PrefetchBroker::enqueue(const std::string& msg_id)
{
    ready_.push_back(msg_id);
}

bool PrefetchBroker::hasQuota(const ConsumerSlot& cs) const
{
    auto it = channels_.find(cs.channel_id);
    if (it == channels_.end()) {
        return true;
    }
    const ChannelQos& qos = it->second;
    if (qos.prefetch_count == 0) {
        return true;
    }
    if (qos.scope == PrefetchScope::kPerConsumer) {
        return cs.in_flight.size() < qos.prefetch_count;
    }
    return qos.unacked_total < qos.prefetch_count;
}

size_t PrefetchBroker::dispatchAvailable()
{
    if (consumers_.empty()) {
        return 0;
    }
    size_t dispatched = 0;
    while (!ready_.empty()) {
        bool sent_this_round = false;
        for (size_t step = 0; step < consumers_.size(); ++step) {
            const size_t idx = (rr_cursor_ + step) % consumers_.size();
            ConsumerSlot& cs = consumers_[idx];
            if (!hasQuota(cs)) {
                continue;
            }
            cs.in_flight.push_back(std::move(ready_.front()));
            ready_.pop_front();
            cs.peak_unacked = std::max(cs.peak_unacked, cs.in_flight.size());
            ++cs.total_delivered;
            ++channels_[cs.channel_id].unacked_total;

            rr_cursor_ = (idx + 1) % consumers_.size();
            ++dispatched;
            sent_this_round = true;
            break;
        }
        if (!sent_this_round) {
            break;
        }
    }
    return dispatched;
}

bool PrefetchBroker::ackOldest(const std::string& consumer_id, std::string& out_msg_id)
{
    for (auto& cs : consumers_) {
        if (cs.id == consumer_id) {
            if (cs.in_flight.empty()) {
                return false;
            }
            out_msg_id = std::move(cs.in_flight.front());
            cs.in_flight.pop_front();
            ++cs.total_acked;
            ++total_acked_;
            auto& ch_unacked = channels_[cs.channel_id].unacked_total;
            if (ch_unacked > 0) {
                --ch_unacked;
            }
            return true;
        }
    }
    return false;
}

size_t PrefetchBroker::channelUnacked(const std::string& channel_id) const
{
    auto it = channels_.find(channel_id);
    return (it == channels_.end()) ? 0 : it->second.unacked_total;
}

ConsumerSnapshot PrefetchBroker::consumerStats(const std::string& consumer_id) const
{
    for (const auto& cs : consumers_) {
        if (cs.id == consumer_id) {
            return ConsumerSnapshot{
                cs.id,
                cs.channel_id,
                cs.in_flight.size(),
                cs.peak_unacked,
                cs.total_delivered,
                cs.total_acked
            };
        }
    }
    throw std::runtime_error("unknown consumer: " + consumer_id);
}
