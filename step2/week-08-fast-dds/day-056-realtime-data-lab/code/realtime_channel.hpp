#pragma once

#include "health_watchdog.hpp"
#include "lab_types.hpp"
#include "realtime_discovery.hpp"
#include "shared_data_pool.hpp"

#include <deque>
#include <map>
#include <optional>
#include <string>

struct LabLoanHandle {
    std::size_t slot_index = 0;
    const RealtimeFrame* ptr = nullptr;
};

class RealtimeDataChannel {
public:
    RealtimeDataChannel(std::size_t pool_capacity, int64_t deadline_ms, int64_t lease_ms);

    void registerPublisher(const DiscoveryRecord& pub);
    bool registerSubscriber(const DiscoveryRecord& sub);

    // Returns pointer to published zero-copy slot, or nullptr if pool exhausted.
    const RealtimeFrame* publishFrame(int64_t seq, int64_t now_ms, const std::string& payload);

    std::optional<LabLoanHandle> takeLoan(const std::string& sub_id);
    void returnLoan(const LabLoanHandle& handle);

    void sendHeartbeat(int64_t now_ms);
    void crashPublisher();
    void advanceTime(int64_t now_ms);

    bool isSubscriberMatched(const std::string& sub_id) const;
    std::size_t freeSlots() const;
    RealtimeMetrics metrics() const;

private:
    RealtimeDiscovery discovery_;
    SharedDataPool pool_;
    HealthWatchdog watchdog_;
    std::map<std::string, std::deque<std::size_t>> sub_queues_;
    std::size_t frames_published_ = 0;
};
