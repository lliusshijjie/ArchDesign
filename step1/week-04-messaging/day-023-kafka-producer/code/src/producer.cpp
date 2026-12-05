#include "producer.hpp"

#include <functional>
#include <stdexcept>
#include <utility>

namespace archdesign {

Producer::Producer(Broker& broker, ProducerConfig config)
    : broker_(broker), config_(config),
      accumulator_(AccumulatorConfig{config.batch_size, config.linger_ms, config.buffer_memory,
                                     config.idempotent}),
      producer_id_(broker.init_producer()) {}

void Producer::send(Partition partition, std::string key, std::string value, i64 now_ms) {
    accumulator_.append(partition, Record{std::move(key), std::move(value), now_ms}, now_ms);
}

std::vector<ProduceResult> Producer::poll(i64 now_ms) {
    return dispatch(accumulator_.ready(now_ms));
}

std::vector<ProduceResult> Producer::flush(i64 now_ms) {
    (void)now_ms;
    return dispatch(accumulator_.drain_all());
}

std::vector<ProduceResult> Producer::dispatch(
    const std::vector<std::shared_ptr<ProducerBatch>>& batches) {
    std::vector<ProduceResult> results;
    // max.in.flight 在生产环境限制每连接未确认请求数；本课的 dispatch 是同步的，
    // 一次只处理一个 batch，因此不会出现多个未确认请求。配置保留在 ProducerConfig 里，
    // 用于文章对照真实 Sender 的并发窗口。
    for (const auto& batch : batches) {
        if (config_.idempotent && batch->sequence() < 0) {
            batch->set_producer_id(producer_id_);
            // Kafka 的 sequence 按“记录”递增；一个 batch 占 record_count 个序号。
            const std::int64_t sequence = next_sequence_[batch->partition()];
            next_sequence_[batch->partition()] +=
                static_cast<std::int64_t>(batch->record_count());
            batch->set_sequence(sequence);
        }

        ProduceResult result;
        int attempts = 0;
        while (true) {
            ++attempts;
            batch->increment_attempts();
            try {
                result = broker_.produce(*batch, config_.acks);
                result.attempts = attempts;
                break;
            } catch (const std::exception& e) {
                if (attempts >= config_.retries + 1) {
                    result.attempts = attempts;
                    result.error = e.what();
                    break;
                }
            }
        }
        results.push_back(result);
    }
    return results;
}

std::size_t Producer::pending_batches() const { return accumulator_.batch_count(); }

u64 Producer::pending_bytes() const { return accumulator_.bytes(); }

ProducerId Producer::producer_id() const { return producer_id_; }

const ProducerConfig& Producer::config() const { return config_; }

Partition partition_for(const std::string& key, int partition_count) {
    if (partition_count <= 0) throw std::invalid_argument("partition_count must be positive");
    return static_cast<Partition>(std::hash<std::string>{}(key) %
                                  static_cast<std::size_t>(partition_count));
}

}  // namespace archdesign
