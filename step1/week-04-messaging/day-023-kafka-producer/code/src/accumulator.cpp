#include "accumulator.hpp"

#include <stdexcept>
#include <utility>

namespace archdesign {

RecordAccumulator::RecordAccumulator(AccumulatorConfig config) : config_(std::move(config)) {}

std::shared_ptr<ProducerBatch> RecordAccumulator::append(Partition partition, Record record,
                                                         i64 now_ms) {
    const u64 size = record_size(record);
    if (bytes_ + size > config_.buffer_memory) {
        throw std::runtime_error("producer buffer full");
    }

    auto& queue = batches_[partition];
    if (!queue.empty() && queue.back()->try_append(record)) {
        bytes_ += size;
        ++records_;
        return queue.back();
    }

    auto batch = std::make_shared<ProducerBatch>(partition, config_.batch_size, now_ms,
                                                 config_.idempotent);
    (void)batch->try_append(record);
    queue.push_back(batch);
    bytes_ += size;
    ++records_;
    return batch;
}

std::vector<std::shared_ptr<ProducerBatch>> RecordAccumulator::ready(i64 now_ms) {
    std::vector<std::shared_ptr<ProducerBatch>> out;
    for (auto& [partition, queue] : batches_) {
        (void)partition;
        std::deque<std::shared_ptr<ProducerBatch>> keep;
        for (auto& batch : queue) {
            if (batch->ready(now_ms, config_.linger_ms)) {
                bytes_ -= batch->bytes();
                records_ -= batch->record_count();
                out.push_back(batch);
            } else {
                keep.push_back(batch);
            }
        }
        queue = std::move(keep);
    }
    return out;
}

std::vector<std::shared_ptr<ProducerBatch>> RecordAccumulator::drain_all() {
    std::vector<std::shared_ptr<ProducerBatch>> out;
    for (auto& [partition, queue] : batches_) {
        (void)partition;
        for (auto& batch : queue) out.push_back(batch);
        queue.clear();
    }
    bytes_ = 0;
    records_ = 0;
    return out;
}

u64 RecordAccumulator::bytes() const { return bytes_; }

std::size_t RecordAccumulator::batch_count() const {
    std::size_t count = 0;
    for (const auto& [partition, queue] : batches_) {
        (void)partition;
        count += queue.size();
    }
    return count;
}

std::size_t RecordAccumulator::record_count() const { return records_; }

const AccumulatorConfig& RecordAccumulator::config() const { return config_; }

}  // namespace archdesign
