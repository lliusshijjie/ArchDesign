---
week: 4
theme: "消息队列"
days: "22–28"
status: ready
---

# Week 04 入门：消息队列

> 一句话：消息队列像一条**按时间印刷、可以分段翻阅的报纸生产线**——生产者把消息排进版面，broker 把报纸装订成册，消费者拿着自己的订阅进度往后读；难点不是“印出来”，而是**顺序、积压、重放、确认和故障时的边界**。

## 0. 为什么先读这篇

Week 04 会连续出现这些词：

- Kafka：topic、partition、offset、segment、sparse index、page cache、sendfile、ISR、HW/LEO、rebalance；
- RocketMQ：CommitLog、ConsumeQueue、IndexFile、事务消息、延迟消息；
- Pulsar：broker、BookKeeper、ledger、segment、tiered storage；
- 投递语义：at-most-once、at-least-once、exactly-once、幂等、Outbox、CDC。

如果直接看源码，很容易变成“每个词都认识，连起来不知道在干嘛”。这篇先用一条订单事件流，把整周串起来。

读完你应该能用自己的话解释：

1. 为什么消息队列的存储核心通常是「追加日志 + 偏移量」，而不是「数据库表 + 状态字段」？
2. 生产者、broker、消费者各自负责哪一段可靠性？「恰好一次」到底是谁的承诺？
3. 积压、重平衡、重复消费、顺序消费，分别会在哪一层出问题？

## 1. 一句话直觉

> 消息队列把「发送」和「处理」解耦：生产者只负责把事件追加到一条有序日志，消费者只负责按自己的进度往后读；broker 负责保存、复制和分配这条日志。**顺序来自日志，进度来自 offset，可靠性来自确认与重试。**

## 2. 一个贯穿本周的小例子

```text
订单服务产生：
  order-1001 created  amount=30
  order-1001 paid     amount=30
  order-1002 created  amount=50
  order-1001 shipped

库存服务、积分服务、风控服务分别订阅：
  - 库存关心 created / cancelled
  - 积分关心 paid
  - 风控关心所有事件

问题：
  1. 这三个服务如何各自读到全部事件，而互不抢消息？
  2. 某个服务重启后，从哪里继续读？
  3. 重复投递一条 paid，积分会不会加两次？
  4. 订单 1001 的事件会不会被 1002 插队？
  5. broker 磁盘满了，最老的消息怎么删？
```

W4 的每一课，都可以围绕这条订单流问下去。

## 3. 生活类比

| 消息队列里的东西 | 生活里的东西 | 为什么像 |
|---|---|---|
| topic | 报纸栏目 | 一类消息的逻辑分类 |
| partition | 分叠印刷的版面 | 同一 partition 内有序，不同 partition 并行 |
| offset | 版面里的行号 | 消费者靠它记住读到哪 |
| segment | 装订好的一册 | 按大小/时间切分，便于删除和查找 |
| sparse index | 每册的目录页 | 不记录每一行，只记录每隔一段的位置 |
| page cache | 印刷厂手边的纸 | OS 缓存，读热数据不必回磁盘 |
| sendfile / zero-copy | 直接把纸递到窗口 | 不把数据搬进用户空间 |
| producer batch | 一次送一摞纸 | 批量压缩、批量发送 |
| consumer group | 一群分拣员 | 组内分工，组间各读一份 |
| rebalance | 重新分配工位 | 消费者增减时重新分分区 |
| commit offset | 在订阅卡上盖章 | 记录消费进度 |
| ISR | 已经抄完的副本 | 和 leader 保持同步的副本集合 |
| at-least-once | 宁可重送，不可漏送 | 处理了但没确认会重试 |
| exactly-once | 账目只记一次 | 需要事务/幂等/去重共同保证 |
| Outbox | 先把信放进发件箱 | 业务事务和消息发送的一致性 |

## 4. 概念地图

```mermaid
flowchart LR
    P[Producer] -->|batch / acks| T[Topic]
    T --> P0[Partition 0<br/>append-only log]
    T --> P1[Partition 1]
    P0 --> S0[Segment files]
    P0 --> I0[Sparse offset index]
    P0 --> C0[Consumer group A]
    P0 --> C1[Consumer group B]
    C0 --> O0[Committed offsets]
    P0 -.replicate.-> R0[Follower / ISR]
    P0 -.zero-copy.-> C0
    P0 -.retention.-> D[Delete old segments]
    S0 --> R[(Page cache / disk)]
```

## 5. 术语翻译表

| 术语 | 先用一句人话解释 | 本周会在哪里出现 |
|---|---|---|
| topic / partition | 一类消息 / 一类消息的一个有序分片 | Day 22 |
| offset | 消息在 partition 里的逻辑行号 | Day 22、24 |
| segment | 按大小切分的日志文件 | Day 22 |
| sparse index | 每隔一段记录一个「offset -> 文件位置」 | Day 22 |
| page cache | 操作系统帮你看住的最近读过的文件页 | Day 22 |
| sendfile / zero-copy | 内核直接把文件页送到 socket | Day 22 |
| RecordAccumulator | 生产者的待发送批次池 | Day 23 |
| PID / sequence | 幂等生产者的身份和序号 | Day 23 |
| acks / ISR | 要等几个副本确认 / 同步副本集合 | Day 23 |
| consumer group | 一组消费者，组内分 partition | Day 24 |
| rebalance | 消费者变化时重新分配 partition | Day 24 |
| generation | 消费组的「届数」，防止旧成员乱提交 | Day 24 |
| CommitLog | RocketMQ 的统一提交日志 | Day 25 |
| ConsumeQueue | 按队列建的轻量索引 | Day 25 |
| BookKeeper ledger | Pulsar 的分布式日志段 | Day 26 |
| tiered storage | 冷数据下沉到对象存储 | Day 26 |
| at-least-once | 可能重复，但尽量不丢 | Day 27 |
| idempotent consumer | 同一条消息处理多次，结果一样 | Day 27 |
| Outbox | 业务表旁边放一张待发送表 | Day 27 |

## 6. 本周要回答的问题

1. Kafka 为什么用「分段日志 + 稀疏索引 + page cache + sendfile」，而不是 B+ 树或一个大文件？
2. 生产者如何用 batch、acks、幂等和 `max.in.flight` 在吞吐与可靠性之间取舍？
3. 消费者组如何分配 partition、提交 offset、处理重平衡和重复消费？
4. RocketMQ 的 CommitLog + ConsumeQueue 与 Kafka 的分区日志有什么相同/不同？
5. Pulsar 的存算分离和 tiered storage 解决了什么 Kafka 不容易解决的问题？
6. 「恰好一次」需要哪些层共同保证？Outbox、幂等键、去重表各自补哪一段？

## 7. 两条阅读路线

**直觉轨道（基础不牢先走这条）**

- 只读：一句话直觉、订单例子、生活类比、概念图、术语表、每课的模式卡片。
- 跳过：Kafka Scala 源码、BookKeeper 协议、事务消息的状态机。
- 目标：能画出「producer → partition log → segment/index → consumer group → offset」的图，能解释为什么会重复、会积压、会重平衡。

**源码轨道（第二遍）**

- Day 22：Kafka `Log` / `LogSegment` / `OffsetIndex` / `FileRecords.writeTo`；
- Day 23：`RecordAccumulator` / `Sender` / `TransactionManager`；
- Day 24：`GroupCoordinator` / `JoinGroup` / `SyncGroup` / `OffsetCommit`；
- Day 25：RocketMQ `CommitLog` / `ReproduceConsumeQueue` / `IndexFile`；
- Day 26：Pulsar `ManagedLedger` / BookKeeper；
- Day 27：幂等消费、Outbox、CDC；
- Day 28：把日志 + offset + ack + 重试装成一个 Mini Broker。

## 8. 先记住这几句话

1. **顺序只在 partition 内成立**；跨 partition 没有全局顺序。
2. **offset 是消费者进度，不是消息的全局 ID**；不同 partition 的 offset 不能比较。
3. **追加日志擅长顺序写和批量读，不擅长随机更新**；删除靠 segment 整体淘汰，不靠原地改。
4. **page cache 是 Kafka 吞吐的一半**；sendfile 省的是用户态拷贝，不是磁盘 I/O。
5. **至少一次是默认现实，恰好一次是端到端工程**；broker 的事务不覆盖你的业务副作用。
6. **重平衡不是免费的**；它暂停消费、重复投递、放大延迟，能少发生就少发生。

## 9. 常见误解

| 容易误解 | 更准确的理解 |
|---|---|
| Kafka 是一个大文件 | 每个 partition 由多个 segment 组成，按大小/时间滚动 |
| offset 是全局唯一的 | offset 只在 partition 内唯一；跨 partition 不可比 |
| Kafka 写入磁盘所以慢 | 顺序写 + page cache + 批量；慢的是 fsync/网络/重平衡 |
| zero-copy 完全不拷贝 | 省掉用户态数据拷贝，仍有 DMA 和内核→socket 的描述符操作 |
| consumer 提交了 offset 就不会重复 | 提交前崩溃会重复；提交后处理失败会丢 |
| exactly-once 只靠 Kafka 事务 | 还要业务幂等/事务边界；跨系统仍是分布式问题 |
| 消费者越多越快 | 超过 partition 数的消费者会空闲；重平衡成本上升 |
| 消息队列可以当数据库 | 它擅长日志/流，不擅长随机查询、事务和多键索引 |

## 10. 本周实验与不变量

- **实验**：写一个 append-only segment log，观察 segment 滚动、稀疏索引、按 offset 读、retention 删除；再用计数模型对比 buffered copy 与 zero-copy 的 CPU 拷贝次数。
- **不变量**：
  1. 同一 partition 内 offset 严格递增；
  2. segment 内记录按 offset 有序；
  3. 索引只指向真实存在的记录；
  4. 删除只删整段，不删段中间；
  5. 消费者只能从已提交的 offset 继续。
- **失败注入**：段文件截断、索引损坏、broker 重启、消费者崩溃、重复投递、积压到 retention 边界。

## 11. 下一步

从 **Day 22 · Kafka 日志：分段、索引与零拷贝** 开始。

第一遍只读「为什么分段 + 稀疏索引怎么查 + zero-copy 省了什么」，不要一开始啃 Kafka 的 Scala 源码。
