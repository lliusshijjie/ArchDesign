#include "reader_history.hpp"

#include <stdexcept>

ReaderHistory::ReaderHistory(HistoryQos history_qos, ResourceLimitsQos limits)
    : history_qos_(history_qos), limits_(limits)
{
    if (history_qos_.kind == HistoryKind::KeepLast && history_qos_.depth == 0) {
        throw std::invalid_argument("KeepLast depth must be positive");
    }
    if (limits_.max_samples == 0) {
        throw std::invalid_argument("max_samples must be positive");
    }
}

WriteStatus ReaderHistory::receiveChange(const CacheChange& change)
{
    if (history_qos_.kind == HistoryKind::KeepLast) {
        const std::size_t cap = std::min(history_qos_.depth, limits_.max_samples);
        while (cache_.size() >= cap) {
            cache_.pop_front();
            ++overwritten_count_;
        }
        cache_.push_back(change);
        return WriteStatus::Ok;
    }

    if (cache_.size() >= limits_.max_samples) {
        ++rejected_count_;
        return WriteStatus::ResourceLimitReached;
    }
    cache_.push_back(change);
    return WriteStatus::Ok;
}

std::vector<CacheChange> ReaderHistory::readAll() const
{
    return std::vector<CacheChange>(cache_.begin(), cache_.end());
}

std::vector<CacheChange> ReaderHistory::takeAll()
{
    std::vector<CacheChange> out(cache_.begin(), cache_.end());
    cache_.clear();
    return out;
}

HistoryMetrics ReaderHistory::metrics() const
{
    return HistoryMetrics{cache_.size(), overwritten_count_, rejected_count_};
}
