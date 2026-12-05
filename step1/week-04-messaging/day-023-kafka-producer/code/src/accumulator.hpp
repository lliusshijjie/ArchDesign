// accumulator.hpp
//
// RecordAccumulator：按 partition 攒批，按 batch.size / linger.ms 变“可发送”。
// buffer.memory 是生产者侧的内存上限；满了会阻塞或抛错（本课用抛错模拟背压）。

#pragma once

#include <cstddef>
#include <deque>
#include <map>
#include <memory>
#include <vector>

#include "batch.hpp"
#include "common.hpp"

namespace archdesign {

struct AccumulatorConfig {
    std::size_t batch_size = 128;
    i64 linger_ms = 10;
    std::size_t buffer_memory = 4096;
    bool idempotent = false;
};

class RecordAccumulator {
public:
    explicit RecordAccumulator(AccumulatorConfig config);

    std::shared_ptr<ProducerBatch> append(Partition partition, Record record, i64 now_ms);
    std::vector<std::shared_ptr<ProducerBatch>> ready(i64 now_ms);
    std::vector<std::shared_ptr<ProducerBatch>> drain_all();

    u64 bytes() const;
    std::size_t batch_count() const;
    std::size_t record_count() const;
    const AccumulatorConfig& config() const;

private:
    AccumulatorConfig config_;
    std::map<Partition, std::deque<std::shared_ptr<ProducerBatch>>> batches_;
    u64 bytes_ = 0;
    std::size_t records_ = 0;
};

}  // namespace archdesign
