#include "writer_history.hpp"

#include <stdexcept>

WriterHistory::WriterHistory(HistoryQos history_qos, ResourceLimitsQos limits)
    : history_qos_(history_qos), limits_(limits)
{
    if (history_qos_.kind == HistoryKind::KeepLast && history_qos_.depth == 0) {
        throw std::invalid_argument("KeepLast depth must be positive");
    }
    if (limits_.max_samples == 0) {
        throw std::invalid_argument("max_samples must be positive");
    }
}

WriteStatus WriterHistory::addChange(int64_t seq, const std::string& payload)
{
    if (history_qos_.kind == HistoryKind::KeepLast) {
        const std::size_t cap = std::min(history_qos_.depth, limits_.max_samples);
        while (changes_.size() >= cap) {
            changes_.pop_front();
            ++evicted_count_;
        }
        changes_.push_back(CacheChange{seq, payload});
        return WriteStatus::Ok;
    }

    // KeepAll refuses new samples when max_samples is reached until ACKs free slots.
    if (changes_.size() >= limits_.max_samples) {
        ++rejected_count_;
        return WriteStatus::ResourceLimitReached;
    }
    changes_.push_back(CacheChange{seq, payload});
    return WriteStatus::Ok;
}

std::size_t WriterHistory::acknowledgeUpTo(int64_t ack_seq)
{
    std::size_t removed = 0;
    while (!changes_.empty() && changes_.front().seq <= ack_seq) {
        changes_.pop_front();
        ++removed;
    }
    return removed;
}

std::vector<CacheChange> WriterHistory::retainedChanges() const
{
    return std::vector<CacheChange>(changes_.begin(), changes_.end());
}

HistoryMetrics WriterHistory::metrics() const
{
    return HistoryMetrics{changes_.size(), evicted_count_, rejected_count_};
}
