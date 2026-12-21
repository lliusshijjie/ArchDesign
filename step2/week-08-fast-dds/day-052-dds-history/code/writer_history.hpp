#pragma once

#include "history_types.hpp"

#include <cstdint>
#include <deque>
#include <vector>

class WriterHistory {
public:
    WriterHistory(HistoryQos history_qos, ResourceLimitsQos limits);

    WriteStatus addChange(int64_t seq, const std::string& payload);
    std::size_t acknowledgeUpTo(int64_t ack_seq);

    std::vector<CacheChange> retainedChanges() const;
    HistoryMetrics metrics() const;

private:
    HistoryQos history_qos_;
    ResourceLimitsQos limits_;
    std::deque<CacheChange> changes_;
    std::size_t evicted_count_ = 0;
    std::size_t rejected_count_ = 0;
};
