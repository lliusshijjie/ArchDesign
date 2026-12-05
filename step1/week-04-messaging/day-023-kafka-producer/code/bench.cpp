// bench.cpp
//
// 小基准：攒批发送吞吐、batch 数、幂等开销。

#include <chrono>
#include <cstddef>
#include <iostream>
#include <string>

#include "tests/test_support.hpp"

namespace archdesign::test {

namespace {
using Clock = std::chrono::steady_clock;

std::size_t elapsed_us(Clock::time_point start) {
    return static_cast<std::size_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count());
}
}  // namespace

void run_bench() {
    constexpr int kRecords = 100'000;
    Broker broker;
    ProducerConfig config;
    config.batch_size = 16 * 1024;
    config.linger_ms = 10;
    config.buffer_memory = 64 * 1024 * 1024;
    config.acks = AckMode::Leader;
    Producer producer(broker, config);

    const auto send_start = Clock::now();
    for (int i = 0; i < kRecords; ++i) {
        producer.send(0, "key-" + std::to_string(i), "value-0123456789abcdef", kEpoch + i);
    }
    const auto send_us = elapsed_us(send_start);
    std::cout << "== send ==\n"
              << "  " << kRecords << " 条： " << send_us << "us；batches="
              << producer.pending_batches() << "；bytes=" << producer.pending_bytes() << "\n\n";

    const auto flush_start = Clock::now();
    const auto results = producer.flush(kEpoch + 1000);
    const auto flush_us = elapsed_us(flush_start);
    std::cout << "== flush ==\n"
              << "  batches=" << results.size() << "： " << flush_us << "us；broker records="
              << broker.record_count(0) << "\n\n";

    Broker idem_broker;
    ProducerConfig idem = config;
    idem.idempotent = true;
    Producer idem_producer(idem_broker, idem);
    for (int i = 0; i < kRecords; ++i) {
        idem_producer.send(0, "key-" + std::to_string(i), "value-0123456789abcdef", kEpoch + i);
    }
    const auto idem_start = Clock::now();
    const auto idem_results = idem_producer.flush(kEpoch + 1000);
    const auto idem_us = elapsed_us(idem_start);
    std::cout << "== idempotent flush ==\n"
              << "  batches=" << idem_results.size() << "： " << idem_us
              << "us；broker records=" << idem_broker.record_count(0) << "\n";
}

}  // namespace archdesign::test
