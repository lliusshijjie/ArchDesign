// batch.hpp
//
// ProducerBatch：一个 partition 上攒起来的一批记录。
// 批量是 Kafka Producer 吞吐的核心：压缩、网络、broker 追加都按 batch 摊销。

#pragma once

#include <cstddef>
#include <vector>

#include "common.hpp"

namespace archdesign {

class ProducerBatch {
public:
    ProducerBatch(Partition partition, std::size_t max_bytes, i64 created_at_ms,
                  bool idempotent);

    bool try_append(const Record& record);
    bool full() const;
    bool ready(i64 now_ms, i64 linger_ms) const;

    Partition partition() const;
    std::size_t max_bytes() const;
    u64 bytes() const;
    std::size_t record_count() const;
    const std::vector<Record>& records() const;
    i64 created_at_ms() const;

    bool idempotent() const;
    ProducerId producer_id() const;
    void set_producer_id(ProducerId pid);
    std::int64_t sequence() const;
    void set_sequence(std::int64_t sequence);
    std::int64_t last_sequence() const;

    int attempts() const;
    void increment_attempts();

private:
    Partition partition_;
    std::size_t max_bytes_;
    i64 created_at_ms_;
    bool idempotent_;
    u64 bytes_ = 0;
    std::vector<Record> records_;
    ProducerId producer_id_ = -1;
    std::int64_t sequence_ = -1;
    int attempts_ = 0;
};

}  // namespace archdesign
