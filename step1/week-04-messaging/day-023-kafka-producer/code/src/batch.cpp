#include "batch.hpp"

namespace archdesign {

ProducerBatch::ProducerBatch(Partition partition, std::size_t max_bytes, i64 created_at_ms,
                             bool idempotent)
    : partition_(partition), max_bytes_(max_bytes == 0 ? 1 : max_bytes),
      created_at_ms_(created_at_ms), idempotent_(idempotent) {}

bool ProducerBatch::try_append(const Record& record) {
    const u64 size = record_size(record);
    if (!records_.empty() && bytes_ + size > max_bytes_) return false;
    records_.push_back(record);
    bytes_ += size;
    return true;
}

bool ProducerBatch::full() const {
    return !records_.empty() && bytes_ >= max_bytes_;
}

bool ProducerBatch::ready(i64 now_ms, i64 linger_ms) const {
    return full() || (now_ms - created_at_ms_ >= linger_ms && !records_.empty());
}

Partition ProducerBatch::partition() const { return partition_; }

std::size_t ProducerBatch::max_bytes() const { return max_bytes_; }

u64 ProducerBatch::bytes() const { return bytes_; }

std::size_t ProducerBatch::record_count() const { return records_.size(); }

const std::vector<Record>& ProducerBatch::records() const { return records_; }

i64 ProducerBatch::created_at_ms() const { return created_at_ms_; }

bool ProducerBatch::idempotent() const { return idempotent_; }

ProducerId ProducerBatch::producer_id() const { return producer_id_; }

void ProducerBatch::set_producer_id(ProducerId pid) { producer_id_ = pid; }

std::int64_t ProducerBatch::sequence() const { return sequence_; }

void ProducerBatch::set_sequence(std::int64_t sequence) { sequence_ = sequence; }

std::int64_t ProducerBatch::last_sequence() const {
    return sequence_ < 0 ? -1 : sequence_ + static_cast<std::int64_t>(records_.size()) - 1;
}

int ProducerBatch::attempts() const { return attempts_; }

void ProducerBatch::increment_attempts() { ++attempts_; }

}  // namespace archdesign
