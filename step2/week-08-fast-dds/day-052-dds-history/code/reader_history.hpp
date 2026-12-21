#pragma once

#include "history_types.hpp"

#include <deque>
#include <vector>

class ReaderHistory {
public:
    ReaderHistory(HistoryQos history_qos, ResourceLimitsQos limits);

    WriteStatus receiveChange(const CacheChange& change);
    std::vector<CacheChange> readAll() const;
    std::vector<CacheChange> takeAll();

    HistoryMetrics metrics() const;

private:
    HistoryQos history_qos_;
    ResourceLimitsQos limits_;
    std::deque<CacheChange> cache_;
    std::size_t overwritten_count_ = 0;
    std::size_t rejected_count_ = 0;
};
