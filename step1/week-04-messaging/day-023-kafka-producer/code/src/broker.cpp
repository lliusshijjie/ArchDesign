#include "broker.hpp"

namespace archdesign {

ProducerId Broker::init_producer() { return next_pid_++; }

ProduceResult Broker::produce(const ProducerBatch& batch, AckMode acks) {
    if (fail_next_ > 0) {
        --fail_next_;
        throw BrokerUnavailable();
    }
    if (acks == AckMode::All && isr_ < min_isr_) {
        throw NotEnoughReplicas();
    }

    auto& log = logs_[batch.partition()];
    const auto key = std::make_pair(batch.producer_id(), batch.partition());

    if (batch.idempotent()) {
        if (batch.sequence() < 0) throw OutOfOrderSequence();
        auto it = sequences_.find(key);
        if (it != sequences_.end()) {
            const SequenceState& state = it->second;
            const bool exact_duplicate =
                batch.sequence() == state.last_sequence -
                                        static_cast<std::int64_t>(batch.record_count()) + 1 &&
                batch.last_sequence() == state.last_sequence;
            if (exact_duplicate) {
                return ProduceResult{acks != AckMode::None, true, state.last_base, 0, ""};
            }
            if (batch.sequence() <= state.last_sequence) throw OutOfOrderSequence();
            if (batch.sequence() != state.last_sequence + 1) throw OutOfOrderSequence();
        } else if (batch.sequence() != 0) {
            throw OutOfOrderSequence();
        }
    }

    const Offset base = static_cast<Offset>(log.size());
    for (const Record& source : batch.records()) {
        Record record = source;
        record.timestamp_ms = source.timestamp_ms;
        log.push_back(std::move(record));
    }

    if (batch.idempotent()) {
        sequences_[key] = SequenceState{batch.last_sequence(), base, batch.record_count()};
    }

    if (fail_after_append_) {
        fail_after_append_ = false;
        throw BrokerUnavailable();
    }

    return ProduceResult{acks != AckMode::None, false, base, 0, ""};
}

std::size_t Broker::record_count(Partition partition) const {
    auto it = logs_.find(partition);
    return it == logs_.end() ? 0 : it->second.size();
}

std::vector<Record> Broker::records(Partition partition) const {
    auto it = logs_.find(partition);
    return it == logs_.end() ? std::vector<Record>{} : it->second;
}

std::size_t Broker::producer_count() const { return static_cast<std::size_t>(next_pid_); }

void Broker::fail_next(int count) { fail_next_ = count; }

void Broker::fail_after_next_append(bool fail) { fail_after_append_ = fail; }

void Broker::set_isr(int isr) { isr_ = isr; }

void Broker::set_min_isr(int min_isr) { min_isr_ = min_isr; }

}  // namespace archdesign
