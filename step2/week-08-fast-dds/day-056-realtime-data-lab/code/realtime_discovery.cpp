#include "realtime_discovery.hpp"

void RealtimeDiscovery::setPublisher(const DiscoveryRecord& pub)
{
    has_publisher_ = true;
    publisher_ = pub;
    evaluateAll();
}

bool RealtimeDiscovery::addSubscriber(const DiscoveryRecord& sub)
{
    subscribers_[sub.id] = sub;
    if (!has_publisher_) {
        matched_[sub.id] = false;
        return false;
    }
    if (isCompatible(publisher_, sub)) {
        matched_[sub.id] = true;
        return true;
    }
    matched_[sub.id] = false;
    ++qos_rejections_;
    return false;
}

void RealtimeDiscovery::removePublisher()
{
    has_publisher_ = false;
    for (auto& [id, flag] : matched_) {
        (void)id;
        flag = false;
    }
}

bool RealtimeDiscovery::isCompatible(const DiscoveryRecord& pub, const DiscoveryRecord& sub) const
{
    if (pub.domain_id != sub.domain_id || pub.topic != sub.topic || pub.type != sub.type) {
        return false;
    }
    if (static_cast<int>(pub.qos.reliability) < static_cast<int>(sub.qos.reliability)) {
        return false;
    }
    if (static_cast<int>(pub.qos.durability) < static_cast<int>(sub.qos.durability)) {
        return false;
    }
    if (pub.qos.deadline_ms > sub.qos.deadline_ms) {
        return false;
    }
    return true;
}

void RealtimeDiscovery::evaluateAll()
{
    if (!has_publisher_) {
        return;
    }
    for (const auto& [id, sub] : subscribers_) {
        if (isCompatible(publisher_, sub)) {
            matched_[id] = true;
        } else {
            matched_[id] = false;
            ++qos_rejections_;
        }
    }
}

bool RealtimeDiscovery::isMatched(const std::string& sub_id) const
{
    const auto it = matched_.find(sub_id);
    return (it != matched_.end()) && it->second;
}

std::vector<std::string> RealtimeDiscovery::matchedSubscriberIds() const
{
    std::vector<std::string> ids;
    for (const auto& [id, ok] : matched_) {
        if (ok) {
            ids.push_back(id);
        }
    }
    return ids;
}

std::size_t RealtimeDiscovery::qosRejectionCount() const
{
    return qos_rejections_;
}

bool RealtimeDiscovery::hasPublisher() const
{
    return has_publisher_;
}
