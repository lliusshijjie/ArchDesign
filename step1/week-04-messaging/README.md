# Week 04 · 消息队列

Day 22–28。先读 **[Week 04 入门：消息队列](00-primer.md)**，再进入各天课程。

本组主题：Kafka 日志/Producer/Consumer Group、RocketMQ、Pulsar、投递语义与 Outbox。

## 已完成

- [Day 22 · Kafka 日志：分段、稀疏索引与零拷贝](day-022-kafka-log/README.md)（segment + sparse index + page cache + sendfile；C++20，14 个 CTest 用例）
- [Day 23 · Kafka Producer：批量、重试与幂等](day-023-kafka-producer/README.md)（RecordAccumulator + acks + PID/sequence 幂等；C++20，14 个 CTest 用例）
- [Day 24 · Kafka Consumer Group：重平衡与位移](day-024-consumer-group/README.md)（JoinGroup/SyncGroup + generation fencing + cooperative；C++20，14 个 CTest 用例）
- [Day 25 · RocketMQ：CommitLog + ConsumeQueue](day-025-rocketmq-commitlog/README.md)（CommitLog + 20B CQ + IndexFile + 半消息/延迟；C++20，14 个 CTest 用例）
- [Day 26 · Pulsar：存算分离与 BookKeeper](day-026-pulsar-bookkeeper/README.md)（BookKeeper ledger + managed ledger + cursor + tiered storage；C++20，14 个 CTest 用例）
- [Day 27 · 可靠投递：至少一次、幂等与 Outbox](day-027-reliable-delivery/README.md)（Outbox + inbox 去重 + 重试/DLQ；C++20，14 个 CTest 用例）
- [Day 28 · 周复盘：Mini Broker](day-028-mini-broker/README.md)（append-only segment + offset + group cursor + ack/retention；C++20，14 个 CTest 用例）

## 待完成

- W4 已完成，下一课进入 W5。
