// demo.cpp
//
// 攒批、acks、重试、重复、幂等去重、顺序。

#include <iostream>
#include <string>

#include "tests/test_support.hpp"

namespace archdesign::test {

namespace {

ProducerConfig base_config() {
    ProducerConfig cfg;
    cfg.batch_size = 100;
    cfg.linger_ms = 10;
    cfg.buffer_memory = 1 << 20;
    cfg.retries = 2;
    return cfg;
}

}  // namespace

void run_demo() {
    std::cout << "== 1. 攒批 ==\n";
    Broker broker;
    Producer producer(broker, base_config());
    for (int i = 0; i < 5; ++i) producer.send(0, "k" + std::to_string(i), "v", kEpoch);
    std::cout << "  5 条记录，pending_batches=" << producer.pending_batches()
              << "，pending_bytes=" << producer.pending_bytes() << "\n";
    const auto batched = producer.flush(kEpoch);
    std::cout << "  flush 后发送了 " << batched.size() << " 个 batch，broker records="
              << broker.record_count(0) << "\n\n";

    std::cout << "== 2. 三种 acks ==\n";
    for (AckMode mode : {AckMode::None, AckMode::Leader, AckMode::All}) {
        Broker b;
        ProducerConfig cfg = base_config();
        cfg.acks = mode;
        Producer p(b, cfg);
        p.send(0, "k", "v", kEpoch);
        const auto r = p.flush(kEpoch);
        std::cout << "  acks=" << (mode == AckMode::None ? "0" : mode == AckMode::Leader ? "1" : "all")
                  << " acked=" << r[0].acked << " error=" << (r[0].error.empty() ? "-" : r[0].error)
                  << "\n";
    }
    std::cout << "\n";

    std::cout << "== 3. 重试 + 重复 ==\n";
    {
        Broker b;
        Producer p(b, base_config());
        b.fail_after_next_append(true);
        p.send(0, "k", "v", kEpoch);
        const auto r = p.flush(kEpoch);
        std::cout << " 非幂等：attempts=" << r[0].attempts << " duplicate=" << r[0].duplicate
                  << " broker records=" << b.record_count(0) << "\n";
    }
    {
        Broker b;
        ProducerConfig cfg = base_config();
        cfg.idempotent = true;
        Producer p(b, cfg);
        b.fail_after_next_append(true);
        p.send(0, "k", "v", kEpoch);
        const auto r = p.flush(kEpoch);
        std::cout << " 幂等：  attempts=" << r[0].attempts << " duplicate=" << r[0].duplicate
                  << " broker records=" << b.record_count(0) << "\n\n";
    }

    std::cout << "== 4. 重试不破坏顺序 ==\n";
    Broker ordered;
    ProducerConfig cfg = base_config();
    cfg.batch_size = 1;
    cfg.idempotent = true;
    Producer p(ordered, cfg);
    ordered.fail_next(1);
    p.send(0, "a", "1", kEpoch);
    p.send(0, "b", "2", kEpoch);
    (void)p.flush(kEpoch);
    const auto records = ordered.records(0);
    std::cout << "  broker 顺序：";
    for (const auto& record : records) std::cout << record.key << " ";
    std::cout << "\n";
}

}  // namespace archdesign::test
