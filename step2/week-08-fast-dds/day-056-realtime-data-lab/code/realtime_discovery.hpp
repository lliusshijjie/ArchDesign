#pragma once

#include "lab_types.hpp"

#include <map>
#include <string>
#include <vector>

class RealtimeDiscovery {
public:
    void setPublisher(const DiscoveryRecord& pub);
    bool addSubscriber(const DiscoveryRecord& sub);
    void removePublisher();

    bool isMatched(const std::string& sub_id) const;
    std::vector<std::string> matchedSubscriberIds() const;
    std::size_t qosRejectionCount() const;
    bool hasPublisher() const;

private:
    bool isCompatible(const DiscoveryRecord& pub, const DiscoveryRecord& sub) const;
    void evaluateAll();

    bool has_publisher_ = false;
    DiscoveryRecord publisher_;
    std::map<std::string, DiscoveryRecord> subscribers_;
    std::map<std::string, bool> matched_;
    std::size_t qos_rejections_ = 0;
};
