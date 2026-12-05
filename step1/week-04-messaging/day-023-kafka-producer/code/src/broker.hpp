// broker.hpp
//
// 模拟 broker 端：按 partition 追加 batch、按 acks 返回、按 (PID, sequence)
// 做幂等去重。故障注入用于验证“重试会不会重复/乱序”。

#pragma once

#include <cstddef>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "batch.hpp"
#include "common.hpp"

namespace archdesign {

class BrokerUnavailable : public std::runtime_error {
public:
    BrokerUnavailable() : std::runtime_error("broker unavailable") {}
};

class OutOfOrderSequence : public std::runtime_error {
public:
    OutOfOrderSequence() : std::runtime_error("out of order sequence") {}
};

class NotEnoughReplicas : public std::runtime_error {
public:
    NotEnoughReplicas() : std::runtime_error("not enough replicas") {}
};

class Broker {
public:
    ProducerId init_producer();

    ProduceResult produce(const ProducerBatch& batch, AckMode acks);

    std::size_t record_count(Partition partition) const;
    std::vector<Record> records(Partition partition) const;
    std::size_t producer_count() const;

    void fail_next(int count);
    void fail_after_next_append(bool fail);
    void set_isr(int isr);
    void set_min_isr(int min_isr);

private:
    struct SequenceState {
        std::int64_t last_sequence = -1;
        Offset last_base = -1;
        std::size_t last_count = 0;
    };

    ProducerId next_pid_ = 0;
    int fail_next_ = 0;
    bool fail_after_append_ = false;
    int isr_ = 2;
    int min_isr_ = 1;
    std::map<Partition, std::vector<Record>> logs_;
    std::map<std::pair<ProducerId, Partition>, SequenceState> sequences_;
};

}  // namespace archdesign
