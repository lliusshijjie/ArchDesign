// producer.hpp
//
// Producer：send 只负责攒批；poll/flush 把 batch 发给 broker。
// 本课用同步 dispatch 模拟 Sender：一个 batch 成功/失败后才处理下一个，
// 因而 max.in.flight 在代码里体现为“每轮最多处理多少批”，生产环境是异步网络。

#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "accumulator.hpp"
#include "broker.hpp"
#include "common.hpp"

namespace archdesign {

struct ProducerConfig {
    std::size_t batch_size = 128;
    i64 linger_ms = 10;
    std::size_t buffer_memory = 4096;
    int retries = 3;
    int max_in_flight = 1;
    AckMode acks = AckMode::Leader;
    bool idempotent = false;
};

class Producer {
public:
    Producer(Broker& broker, ProducerConfig config);

    void send(Partition partition, std::string key, std::string value, i64 now_ms);
    std::vector<ProduceResult> poll(i64 now_ms);
    std::vector<ProduceResult> flush(i64 now_ms);

    std::size_t pending_batches() const;
    u64 pending_bytes() const;
    ProducerId producer_id() const;
    const ProducerConfig& config() const;

private:
    std::vector<ProduceResult> dispatch(const std::vector<std::shared_ptr<ProducerBatch>>& batches);

    Broker& broker_;
    ProducerConfig config_;
    RecordAccumulator accumulator_;
    ProducerId producer_id_;
    std::map<Partition, std::int64_t> next_sequence_;
};

Partition partition_for(const std::string& key, int partition_count);

}  // namespace archdesign
