---
day: "23"
title: "Kafka Producer：批量、重试与幂等"
tool: "Kafka 3.x RecordAccumulator / Sender / ProducerBatch"
source:
  - "clients/src/main/java/org/apache/kafka/clients/producer/RecordAccumulator.java：append、ready、drain、muted"
  - "clients/src/main/java/org/apache/kafka/clients/producer/ProducerBatch.java：records、attempts、sequence、produceFuture"
  - "clients/src/main/java/org/apache/kafka/clients/producer/Sender.java：run、sendProducerData、inFlightRequests"
  - "clients/src/main/java/org/apache/kafka/clients/producer/internals/TransactionManager.java：PID/epoch、sequence、InitProducerId"
  - "Kafka 配置：batch.size、linger.ms、buffer.memory、acks、retries、max.in.flight、enable.idempotence"
patterns:
  - "按 partition 攒批（RecordAccumulator）"
  - "batch.size + linger.ms：吞吐/延迟取舍"
  - "buffer.memory 背压"
  - "acks=0/1/all 与 ISR"
  - "重试 + max.in.flight 的顺序风险"
  - "PID + sequence 幂等去重"
prerequisites:
  - "Day 22 Kafka 日志：offset、segment、leader/ISR"
  - "W4 primer：消息队列的可靠性语义"
  - "基本网络请求/响应、超时、重试概念"
estimated_minutes: 120
primary_language: "C++20"
secondary_language: "Rust"
---

# Day 23 · Kafka Producer：批量、重试与幂等

> **一句话结论**：Producer 的快来自**攒批**，可靠来自**重试**，而重试带来的重复/乱序要靠 **PID + sequence 幂等**和 **max.in.flight** 收敛；`acks` 决定你等谁确认，`delivery.timeout.ms` 决定你愿意等多久。

---

## 0. 本次问题

订单服务要往 Kafka 写 `order-created` 事件，峰值 20 万条/秒：

- 一条一条发太慢，怎么攒批？攒多久？批多大？
- broker 返回超时，重试后会不会重复？会不会把顺序打乱？
- `acks=0/1/all` 分别承诺了什么？什么时候会丢？
- `max.in.flight=5` 为什么会影响顺序？
- `enable.idempotence=true` 到底去重了什么？能跨重启吗？

五个问题对应五组机制：

1. **RecordAccumulator**：按 partition 攒批，`batch.size` + `linger.ms` 决定何时可发；
2. **Sender**：把 batch 发到对应 broker，维护 in-flight 请求；
3. **重试**：超时/可重试错误后重发同一批，受 `retries` / `delivery.timeout.ms` 约束；
4. **acks/ISR**：等 leader、等 ISR，还是不等；
5. **幂等**：PID + epoch + 每 partition sequence，让 broker 识别重复/乱序。

---

## 0.5 先建立直觉

### 一句话直觉

> **Producer 像一个把快递攒满一车再发的仓库。**
>
> `batch.size` 是车厢容量，`linger.ms` 是“最多等多久凑车”，`buffer.memory` 是仓库月台面积。车发出后要等回执（acks）；回执丢了就重发同一车（retry），但重发可能让两车到达顺序反过来，所以每车贴一个**编号（PID + sequence）**，仓库（broker）看到重复编号就只收一次。

### 生活类比

| Kafka Producer 里的东西 | 生活里的东西 | 为什么像 |
|---|---|---|
| RecordAccumulator | 仓库月台 | 按目的地（partition）分堆 |
| ProducerBatch | 一车货 | 一批记录一起压缩/发送 |
| `batch.size` | 车厢容量 | 满了就走 |
| `linger.ms` | 最多等多久凑车 | 等久了延迟高，等短了车不满 |
| `buffer.memory` | 月台面积 | 堆满后新货进不来（背压） |
| Sender | 司机 | 把车开到 broker |
| in-flight | 已发未回执的车 | 太多会堵/乱序 |
| `acks=0` | 寄出不问 | 快，但可能丢 |
| `acks=1` | 仓库管理员签收 | leader 写了，但副本可能没有 |
| `acks=all` | 所有分仓都签收 | 更稳，但更慢 |
| retry | 回执丢了再发一车 | 可能重复 |
| PID | 车队编号 | 标识“哪个 producer 实例” |
| sequence | 每车/每件的序号 | broker 用来去重/查漏 |
| idempotence | 仓库按编号只收一次 | 重试不重复 |
| `max.in.flight` | 同时在路上几车 | 太多可能乱序/重复 |

### 只需要记住三个词

1. **攒批**：吞吐来自 batch，延迟来自 linger；两者是一对矛盾。
2. **确认**：acks 决定“谁签收才算成功”，直接决定丢不丢。
3. **幂等**：PID + sequence 让 broker 能识别重复；它不覆盖你的业务副作用。

### 第一遍可以先跳过

- `Sender` 的 `NetworkClient` 状态机、`InFlightRequests` 的节点级队列；
- `TransactionManager` 的事务状态机、`AddPartitionsToTxn`；
- `delivery.timeout.ms` 与 `request.timeout.ms` 的精确嵌套；
- 本文第 6 节的 C++ 实现和基准代码。

第一遍只读：**0.5、1、2、4、5**，能画出「send → accumulator → batch → Sender → broker → ack/retry」的图，并能回答“重试为什么会重复/乱序”，就够了。

### 先看清“至少一次”的默认现实

```text
send -> batch -> 网络 -> broker append -> ack
                         ^
                         |
                    回执可能丢

ack 丢了：
  producer 不知道 broker 是否写入
  -> 重试
  -> broker 可能收到两次
  -> 没有幂等就是重复
```

Kafka Producer 默认语义是**至少一次**；幂等生产者把“同一 PID + partition + sequence”的重复 batch 去重，但跨会话/跨系统仍需业务幂等。

---

## 1. 设计背景：约束从哪里来

### 1.1 为什么必须攒批

一条消息一条网络请求，成本包括：

- 系统调用/网络包；
- 请求头、认证、CRC；
- broker 的追加/fsync/副本复制；
- 客户端与 broker 的锁/队列操作。

批量把固定成本摊到 N 条记录上：

```text
单条发送：1000 条 -> 1000 次请求
批量发送：1000 条 -> 1~10 个 batch -> 1~10 次请求
```

批量还带来压缩收益：同一个 batch 内 key/value 更相似，压缩率更高。

### 1.2 batch.size 和 linger.ms 的矛盾

- `batch.size` 大：压缩/吞吐更好，但凑满需要更久，内存占用更高；
- `batch.size` 小：延迟低，但请求数多、压缩差；
- `linger.ms` 大：允许等更久凑批，吞吐高、延迟高；
- `linger.ms=0`：有记录就发，延迟低、批量小。

Kafka 的默认 `linger.ms=0`（旧版本）/ 5ms（新版本倾向），实际生产常设 5–100ms，取决于延迟预算。

### 1.3 为什么需要 buffer.memory

Producer 不是无限缓冲：

- 应用发送速度 > 网络/ broker 速度时，batch 会堆积；
- `buffer.memory` 限制总缓冲；满了之后 `send()` 阻塞最多 `max.block.ms`，然后抛异常；
- 这是背压：让应用变慢/失败，而不是 OOM。

### 1.4 为什么重试会重复

请求超时不代表 broker 没写入：

```text
producer -> broker: batch A
broker: append A
broker -> producer: ack（丢包）
producer: 超时，重试 batch A
broker: 又 append 一次 A
```

没有幂等时，broker 无法区分“重试的 A”和“新的 A”，于是重复。

### 1.5 为什么重试会乱序

```text
batch 1 -> broker（失败/超时）
batch 2 -> broker（成功）
batch 1 重试 -> broker（成功）
```

broker 上的顺序变成 2, 1。`max.in.flight=1` 可以避免（同一时刻只有一个未确认请求），但吞吐下降；`max.in.flight>1` 需要幂等/顺序保证。

### 1.6 acks 的三种承诺

| acks | 等谁 | 丢失风险 | 延迟 |
|---|---|---|---|
| `0` | 不等 | producer 发出即认为成功；broker 没收到就丢 | 最低 |
| `1` | leader 写入 | leader 挂了、follower 没复制 -> 丢 | 低 |
| `all` | ISR 都复制 | 只要 ISR 还有副本就不丢；ISR 不足时会失败 | 高 |

`acks=all` 还要配合 `min.insync.replicas`：ISR 数量不足时 broker 拒绝写入，避免“只有 leader 有”的假安全。

### 1.7 关键约束

| 约束 | 具体表现 | 对设计的影响 |
|---|---|---|
| 吞吐 | 单 producer 几十万条/秒 | 攒批、压缩、异步 Sender |
| 延迟 | p99 预算 | linger/batch 不能无限大 |
| 内存 | 应用不能 OOM | buffer.memory + max.block.ms |
| 可靠 | 不能丢 | acks=all + retries + ISR |
| 顺序 | 同 partition 有序 | max.in.flight、幂等 |
| 重复 | 重试可能重复 | PID/sequence 去重 |
| 超时 | 重试不能无限 | delivery.timeout.ms |

### 1.8 三个真实失败模式

**失败模式 1：`acks=0` 当可靠通道。**

发送端认为成功，broker 可能没收到；没有重试，消息直接丢。只适合可丢的日志/指标。

**失败模式 2：`retries` 很大但没有幂等。**

网络抖动时同一批被重发多次，broker 重复写入；下游重复扣款/重复发券。

**失败模式 3：`max.in.flight>1` + 重试 + 非幂等。**

第一批超时、第二批成功、第一批重试成功，顺序变成 2,1；对顺序敏感的业务直接错乱。

---

## 2. 架构与数据流

### 2.1 Producer 组件图

```mermaid
flowchart LR
    A[App send] --> B[RecordAccumulator]
    B --> C[ProducerBatch<br/>partition 0]
    B --> D[ProducerBatch<br/>partition 1]
    C --> E[Sender]
    D --> E
    E --> F[NetworkClient]
    F --> G[Broker leader]
    G --> H[ISR followers]
    G --> E
    E --> I[Retry / delivery timeout]
    I --> C
```

### 2.2 一条记录的旅程

```mermaid
sequenceDiagram
    participant App
    participant Acc as RecordAccumulator
    participant Sender
    participant Broker
    App->>Acc: send(partition, record)
    Acc->>Acc: 找当前 batch，未满则 append
    Note over Acc: batch 满 or linger 到期
    Acc->>Sender: ready / drain
    Sender->>Broker: ProduceRequest(batch)
    Broker->>Broker: append + 副本
    Broker-->>Sender: ack(offset) 或错误
    alt 可重试错误
        Sender->>Sender: 重试同一 batch
        Sender->>Broker: ProduceRequest(同一 sequence)
    else 成功
        Sender->>App: future 完成
    end
```

### 2.3 批处理状态机

```mermaid
stateDiagram-v2
    [*] --> Accumulating
    Accumulating --> Accumulating: append
    Accumulating --> Ready: batch 满 / linger 到期
    Ready --> InFlight: Sender 发出
    InFlight --> Done: ack
    InFlight --> Retry: 可重试错误/超时
    Retry --> InFlight: 重发（同 sequence）
    InFlight --> Failed: 不可重试/超过 delivery.timeout
    Done --> [*]
    Failed --> [*]
```

### 2.4 关键对象

| 对象 | 职责 | 生命周期 |
|---|---|---|
| `RecordAccumulator` | 按 partition 攒批、ready/drain、buffer 限制 | producer 生命周期 |
| `ProducerBatch` | 一批记录、attempts、sequence、future | 一次 batch |
| `Sender` | 取 ready batch、发请求、处理响应/重试 | 后台线程 |
| `InFlightRequests` | 每个 broker 的未确认请求 | 请求生命周期 |
| `TransactionManager` | PID/epoch、sequence、事务状态 | producer 生命周期 |
| `Metadata` | topic/partition/leader 缓存 | 定期刷新 |
| `ProduceResult` | offset、错误、是否重复 | 一次发送 |

### 2.5 五条不变量

1. **同一 partition 的 batch 顺序 = 应用 send 顺序。** 否则业务顺序错。
2. **重试必须复用同一 batch/sequence。** 换 sequence 会被 broker 当成新 batch。
3. **`max.in.flight` 限制未确认请求。** 无幂等时 >1 可能乱序。
4. **buffer.memory 满时必须背压。** 不能让内存无限涨。
5. **delivery.timeout 是总预算。** 超过后不再重试，交给业务处理。

---

## 3. 源码关键路径（Kafka 3.x）

### 3.1 `RecordAccumulator.append`

`RecordAccumulator` 的核心结构：

```java
ConcurrentMap<TopicPartition, Deque<ProducerBatch>> batches;
```

`append` 的步骤：

1. 找到 partition 对应的 deque；
2. 取最后一个 batch，尝试 `tryAppend`；
3. 如果 batch 满/不存在，创建新 `ProducerBatch`；
4. 检查 `buffer.memory`，不够则阻塞/抛 `BufferExhaustedException`；
5. 返回 `RecordAppendResult`（是否新 batch、是否满、是否可发）。

简化：

```java
public RecordAppendResult append(TopicPartition tp, ...) {
  Deque<ProducerBatch> dq = batches.computeIfAbsent(tp, ...);
  ProducerBatch last = dq.peekLast();
  if (last != null && last.tryAppend(...)) {
    return new RecordAppendResult(future, dq.size() > 1 || last.isFull(), ...);
  }
  ProducerBatch batch = new ProducerBatch(tp, records, now);
  dq.addLast(batch);
  ...
}
```

### 3.2 `ready` / `drain`

`Sender` 每次循环：

1. `accumulator.ready(metadata, now)`：找出哪些 partition 的 batch 可以发；
2. `accumulator.drain(metadata, ready, maxRequestSize, now)`：把 batch 从 deque 取出；
3. 按 broker 分组，构造 `ProduceRequest`；
4. 发请求，记录到 `InFlightRequests`。

`ready` 的条件：

- batch 满（`batch.size`）；
- `linger.ms` 到期；
- 或者 `flush()` 强制。

### 3.3 `ProducerBatch` 与 sequence

`ProducerBatch` 持有：

- `records`：MemoryRecords；
- `attempts`：重试次数；
- `produceFuture`：完成回调；
- `baseOffset`：broker 返回的 offset；
- `sequence`：幂等 producer 的 batch 起始序号。

幂等 producer 在发送前给 batch 设置 `(producerId, epoch, sequence)`；重试时 sequence 不变。

### 3.4 `Sender` 与 `InFlightRequests`

`Sender` 是单线程后台循环：

```text
while running:
  sendProducerData(now)
  client.poll(...)
```

`InFlightRequests` 按 node 维护未确认请求队列；`max.in.flight.requests.per.connection` 限制每个连接的在途请求数。

关键点：

- 无幂等 + 重试 + 多 in-flight：后发的 batch 可能先成功，重试的前批后到 -> 乱序；
- 有幂等：broker 用 sequence 拒绝乱序/重复；Kafka 要求 `max.in.flight<=5` 以保持顺序。

### 3.5 幂等：PID、epoch、sequence

流程：

1. producer 启动后向 broker 发 `InitProducerId`，拿到 `PID` 和 `epoch`；
2. 每个 partition 维护一个递增 sequence；
3. 每个 batch 带 `(PID, epoch, baseSequence)`；
4. broker 按 `(PID, partition)` 记录最后 sequence；
5. 重复 batch（sequence 范围与上次相同）返回上次 offset，不重复写；
6. 跳号/乱序抛 `OutOfOrderSequenceException`。

幂等的边界：

- 只覆盖**同一个 producer 会话**；producer 重启后 PID/epoch 变化；
- 跨会话/跨系统仍需业务幂等键；
- 事务 producer 才能做跨 partition 的 exactly-once 写。

### 3.6 acks 与 ISR

`acks=all` 时，leader 要等 ISR 都复制才返回；如果 ISR 数量 < `min.insync.replicas`，broker 返回 `NOT_ENOUGH_REPLICAS`。这比 `acks=1` 更安全，但延迟更高。

`acks=0` 时，producer 发完就完成 future，不等待响应；没有重试（因为不知道失败）。

### 3.7 超时嵌套

```text
delivery.timeout.ms
  ├── linger.ms（等攒批）
  ├── request.timeout.ms（单次请求）
  └── retry.backoff.ms（重试间隔）
```

`delivery.timeout.ms` 是总预算；超过后 batch 失败，不再重试。`request.timeout.ms` 是单次请求超时；`retries` 是次数上限。三者要一起配，不能只调大 retries。

### 3.8 配置地图

| 配置 | 默认 | 作用 | 调大的代价 |
|---|---|---|---|
| `batch.size` | 16KB | 单 batch 字节 | 延迟/内存 |
| `linger.ms` | 0/5ms | 等攒批时间 | 延迟 |
| `buffer.memory` | 32MB | 总缓冲 | 内存 |
| `max.block.ms` | 60s | buffer 满时阻塞上限 | 应用卡顿 |
| `acks` | all（3.x 默认倾向） | 确认级别 | 延迟 |
| `retries` | 2147483647 | 重试次数 | 重复/延迟 |
| `retry.backoff.ms` | 100ms | 重试间隔 | 恢复慢 |
| `delivery.timeout.ms` | 120s | 总发送预算 | 故障时占用资源 |
| `max.in.flight` | 5 | 每连接在途请求 | 乱序风险 |
| `enable.idempotence` | true（3.x 默认） | 幂等去重 | 额外 PID/sequence 开销 |
| `compression.type` | none | 压缩 | CPU/延迟 |

### 3.9 语言对照

- **RocketMQ**：Producer 也有批量/重试/事务消息；顺序消息靠 MessageQueue 选择 + 单队列串行。
- **Pulsar**：Producer 有 batching、pending queue、chunking；幂等靠 producer name + sequence。
- **RabbitMQ**：publisher confirms 类似 acks；没有 Kafka 的 partition sequence 去重。
- **C++ librdkafka**：`rd_kafka_produce` 攒批，`acks`/`retries`/`enable.idempotence` 配置类似；底层实现是 C。
- **Rust rdkafka**：封装 librdkafka；`FutureProducer` 把 delivery report 变成 future。

---

## 4. 关键设计技巧

### 技巧 1：按 partition 攒批

- **做法**：每个 partition 一个 batch 队列；记录追加到当前 batch，满了再开新 batch。
- **为什么有效**：同一 partition 的记录一起发，broker 一次追加；压缩/网络/锁成本摊薄。
- **代价**：partition 多时 batch 多、内存碎片；热 partition 的 batch 更大。
- **适用边界**：高吞吐消息/日志；低延迟单条场景要减小 linger/batch。

### 技巧 2：batch.size + linger.ms 双阈值

- **做法**：batch 满立即发；未满则等 linger 到期再发。
- **为什么有效**：兼顾吞吐（攒批）和延迟（不无限等）。
- **代价**：linger 大延迟高；batch 大内存高。
- **适用边界**：所有异步 producer；延迟敏感业务把 linger 设小。

### 技巧 3：buffer.memory 背压

- **做法**：总缓冲有上限；满了阻塞 `max.block.ms` 或抛错。
- **为什么有效**：防止应用发送速度超过 broker 时 OOM；把压力传回应用。
- **代价**：应用线程可能阻塞；需要监控 buffer 使用率。
- **适用边界**：所有 producer；不要用无界队列。

### 技巧 4：acks 与 min.insync.replicas 一起配

- **做法**：`acks=all` + `min.insync.replicas=2`（3 副本）。
- **为什么有效**：至少两个副本有数据才确认；单副本故障不丢。
- **代价**：延迟高；ISR 不足时写入失败。
- **适用边界**：不能丢的业务；可丢日志用 acks=1/0。

### 技巧 5：重试 + 幂等

- **做法**：可重试错误重发同一 batch；PID/sequence 让 broker 去重。
- **为什么有效**：网络超时/leader 切换不丢；重复被 broker 识别。
- **代价**：PID/sequence 状态；producer 重启后失效；跨系统仍需业务幂等。
- **适用边界**：至少一次 + 可去重；exactly-once 要事务/幂等消费。

### 技巧 6：max.in.flight 控制顺序窗口

- **做法**：无幂等时设 1 保序；有幂等时可到 5。
- **为什么有效**：减少“后发先到、前批重试后到”的乱序窗口。
- **代价**：吞吐下降；幂等也有窗口上限。
- **适用边界**：顺序敏感 topic；无序 topic 可以更大。

---

## 5. 反例与边界

| 看起来对的用法 | 实际问题 | 正确做法 |
|---|---|---|
| 一条一条同步发 | 吞吐低、延迟高 | 攒批 + 异步 future |
| `batch.size` 设 1MB | 凑批久、内存高 | 按吞吐/延迟压测调 |
| `linger.ms=0` 还怪吞吐低 | batch 很小 | 适当 linger |
| buffer 无上限 | OOM | buffer.memory + max.block.ms |
| `acks=0` 当可靠 | 丢了不知道 | 可靠业务用 all |
| `acks=all` 但 min.insync=1 | 仍可能单副本丢 | min.insync>=2 |
| retries 很大但无幂等 | 重复写 | enable.idempotence |
| max.in.flight 大 + 重试 | 乱序 | 幂等或设 1 |
| 认为幂等能跨重启 | PID/epoch 变了 | 业务幂等键/事务 |
| 只调 request.timeout | 总预算仍可能超 | delivery.timeout 一起配 |

### 压力下会发生什么

- **broker 慢**：in-flight 增加，buffer 堆积，`send()` 阻塞；需要背压/监控。
- **leader 切换**：请求失败/超时，producer 刷新 metadata 重试；可能重复。
- **网络分区**：重试 + 超时；`delivery.timeout` 最终失败；业务要处理。
- **ISR 不足**：acks=all 写入失败；producer 重试；可能长时间不可用。
- **producer 重启**：PID/epoch 变化，幂等状态丢失；旧 batch 的重复无法靠 PID 去重。
- **batch 太大**：broker `max.message.bytes`/`max.request.size` 拒绝；要限制单条/批大小。
- **顺序敏感 + 多 in-flight**：重试导致乱序；用 max.in.flight=1 或幂等。

---

## 6. 最小实现（C++20）

> 目标：把「按 partition 攒批 + linger + buffer 背压 + acks + 重试 + PID/sequence 幂等 + 乱序检测」做成能跑、能测、能破坏的小系统。不是 Kafka 客户端，但每条不变量都有测试。

### 6.1 文件与结构

```text
day-023-kafka-producer/
├── README.md
└── code/
    ├── CMakeLists.txt
    ├── main.cpp                    # 命令行入口
    ├── demo.cpp                    # 攒批/acks/重试/幂等/顺序演示
    ├── bench.cpp                   # 10 万条发送/幂等 flush 基准
    ├── src/
    │   ├── common.hpp              # Record / AckMode / ProduceResult
    │   ├── batch.hpp/.cpp          # ProducerBatch：攒批、满、ready、sequence
    │   ├── accumulator.hpp/.cpp    # 按 partition 攒批 + linger + buffer
    │   ├── broker.hpp/.cpp         # 模拟 broker：append、acks、PID/sequence 去重
    │   └── producer.hpp/.cpp       # send/poll/flush、重试、sequence 分配
    └── tests/
        ├── test_support.hpp/.cpp
        ├── test_registry.cpp       # 14 个用例
        └── tests_producer.cpp      # 攒批/acks/重试/幂等/乱序/背压
```

职责边界：`ProducerBatch` 只管一批记录；`RecordAccumulator` 只管攒批/ready；`Broker` 只管追加/去重；`Producer` 只管发送/重试。所有文件低于 600 行（最大 `tests_producer.cpp` 226 行）。

### 6.2 攒批

```cpp
std::shared_ptr<ProducerBatch> RecordAccumulator::append(Partition partition, Record record,
                                                         i64 now_ms) {
    if (bytes_ + record_size(record) > config_.buffer_memory) {
        throw std::runtime_error("producer buffer full");
    }

    auto& queue = batches_[partition];
    if (!queue.empty() && queue.back()->try_append(record)) {
        bytes_ += record_size(record);
        return queue.back();
    }

    auto batch = std::make_shared<ProducerBatch>(partition, config_.batch_size, now_ms,
                                                 config_.idempotent);
    (void)batch->try_append(record);
    queue.push_back(batch);
    bytes_ += record_size(record);
    return batch;
}
```

### 6.3 ready / linger

```cpp
bool ProducerBatch::ready(i64 now_ms, i64 linger_ms) const {
    return full() || (now_ms - created_at_ms_ >= linger_ms && !records_.empty());
}
```

`full()` 是 `bytes_ >= batch_size`；`linger` 是“创建后等了多久”。两者任一满足即可发。

### 6.4 重试与幂等 sequence

```cpp
if (config_.idempotent && batch->sequence() < 0) {
    batch->set_producer_id(producer_id_);
    const std::int64_t sequence = next_sequence_[batch->partition()];
    next_sequence_[batch->partition()] += static_cast<std::int64_t>(batch->record_count());
    batch->set_sequence(sequence);
}

while (true) {
    ++attempts;
    try {
        result = broker_.produce(*batch, config_.acks);
        break;
    } catch (const std::exception& e) {
        if (attempts >= config_.retries + 1) {
            result.error = e.what();
            break;
        }
    }
}
```

关键：**sequence 按记录数递增**，不是按 batch 数递增；一个 batch 占 `record_count` 个序号。这是本课实现时踩到的坑（见 6.10）。

### 6.5 Broker 去重

```cpp
if (batch.idempotent()) {
    auto it = sequences_.find({batch.producer_id(), batch.partition()});
    if (it != sequences_.end()) {
        const bool duplicate =
            batch.sequence() == it->second.last_sequence - batch.record_count() + 1 &&
            batch.last_sequence() == it->second.last_sequence;
        if (duplicate) return {acks != AckMode::None, true, it->second.last_base, ...};
        if (batch.sequence() <= it->second.last_sequence) throw OutOfOrderSequence();
        if (batch.sequence() != it->second.last_sequence + 1) throw OutOfOrderSequence();
    }
}
```

### 6.6 运行

```bash
cd step1/week-04-messaging/day-023-kafka-producer/code
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

其他入口：

```bash
./build/producer_demo --demo
./build/producer_demo --bench
./build/producer_demo --list
./build/producer_demo --case idempotent_duplicate
```

### 6.7 预期输出（节选）

```text
== 1. 攒批 ==
  5 条记录，pending_batches=2，pending_bytes=135
  flush 后发送了 2 个 batch，broker records=5

== 2. 三种 acks ==
  acks=0 acked=0 error=-
  acks=1 acked=1 error=-
  acks=all acked=1 error=-

== 3. 重试 + 重复 ==
 非幂等：attempts=2 duplicate=0 broker records=2
 幂等：  attempts=2 duplicate=1 broker records=1

== 4. 重试不破坏顺序 ==
  broker 顺序：a b
```

### 6.8 14 个用例

| 组 | 用例 | 验证的不变量 |
|---|---|---|
| 攒批 | `batch_accumulate` | 小记录合并；sequence 按记录数递增 |
| 延迟 | `linger` | 未到 linger 不发，到点发 |
| 强制 | `flush` | flush 忽略 linger |
| 分区 | `partitions` | 每 partition 独立 batch |
| acks | `acks` | 0/1/all 的 acked 语义；ISR 不足失败 |
| 重试 | `retry_success` | 一次失败后重试成功 |
| 重试 | `retry_exhausted` | 超过 retries 报错 |
| 幂等 | `idempotent_duplicate` | append 后失败，重试被去重 |
| 非幂等 | `non_idempotent_duplicate` | 同样故障会重复写 |
| 顺序 | `out_of_order` | sequence 跳号被拒绝 |
| 背压 | `buffer_full` | buffer.memory 上限 |
| 攒批 | `batch_full_ready` | batch 满立即 ready |
| 顺序 | `order_preserved` | 重试不破坏 a/b 顺序 |
| 分区 | `partition_for` | 同 key 稳定分区 |

### 6.9 基准（本机实测）

环境：Windows 11 + MinGW-w64 g++ 15.2，Release（`-O2`），单线程。

| 实验 | 结果 |
|---|---|
| 10 万条 send | 13.8ms；336 个 batch；5.49MB |
| 10 万条 flush | 14.3ms；broker records=100000 |
| 幂等 flush | 13.1ms；broker records=100000 |

数字只说明量级；真实 Kafka 还要加上网络、压缩、副本同步和磁盘 I/O。

### 6.10 三个实现坑

1. **sequence 按 batch 数递增，而不是按记录数。** 第一版每个 batch `sequence++`，第二个 batch 的 sequence 与第一个 batch 的 last sequence 重叠，broker 把后续 batch 当乱序/重复；10 万条只写进 608 条。改成 `sequence += record_count` 后恢复。
2. **重试时重新分配 sequence。** 如果重试前又执行一次 `next_sequence++`，broker 会把重试当新 batch，幂等失效；sequence 必须在 batch 第一次发送时固定，重试复用。
3. **`max.in.flight` 在同步实现里是“假并发”。** 本课 dispatch 一个 batch 成功/失败后才处理下一个，所以不会真正出现多个未确认请求；文章保留这个配置，是为了对照真实 Sender，而不是假装实现了并发。

### 6.11 生产化缺口

这个实现刻意省略了：

1. **真实网络/异步 Sender**：同步调用 broker，没有 NetworkClient/in-flight 队列；
2. **压缩**：没有 gzip/snappy/lz4/zstd；
3. **元数据/分区器**：只有简单 hash，没有 leader 刷新、粘性分区；
4. **事务**：没有 PID epoch 恢复、`InitProducerId`、事务提交/回滚；
5. **delivery.timeout**：只有 retries，没有总预算；
6. **幂等跨会话**：PID 重启后变化，无法去重；
7. **批大小上限**：没有 `max.request.size`/`max.message.bytes`；
8. **监控**：没有 buffer 使用率、in-flight、重试率、batch 大小分布；
9. **多 broker**：单 broker 模拟，没有 leader/follower；
10. **错误分类**：所有异常都重试，没有区分可重试/不可重试。

这些缺口不影响本课的核心不变量，但在生产环境里，每一个都可能变成事故。

---

## 7. 如何借鉴到自己的项目

### 7.1 可以复用的模式

- **按目标攒批**：partition/queue/connection 维度。
- **双阈值发送**：容量满或时间到。
- **有界缓冲 + 背压**：buffer.memory/max.block。
- **确认级别**：acks 对应“谁签收”。
- **重试 + 幂等键**：同一操作重发不重复。
- **顺序窗口**：max.in.flight 限制未确认请求。
- **至少一次 + 业务幂等**：不把 exactly-once 寄托在单层。

### 7.2 接口清单

```text
[ ] 是否按 partition/queue 攒批？batch 大小/linger 是否压测过？
[ ] buffer 是否有上限？满了阻塞还是失败？
[ ] acks 与 min.insync.replicas 是否匹配业务可靠性？
[ ] 重试是否复用同一 batch/sequence？
[ ] 幂等键是否跨重启有效？PID 重启后会怎样？
[ ] max.in.flight 是否与顺序要求匹配？
[ ] delivery.timeout/request.timeout/retries 是否一起配？
[ ] 是否区分可重试/不可重试错误？
[ ] 是否有 batch/in-flight/重试率/buffer 指标？
[ ] 是否做过 leader 切换/超时/重复注入演练？
```

### 7.3 迁移步骤

1. **先做异步攒批**：send 只入队，后台 Sender 发送。
2. **加双阈值**：batch.size + linger.ms。
3. **加有界缓冲**：buffer.memory + 背压。
4. **加 acks/重试**：先至少一次，接受重复。
5. **加幂等**：PID/sequence，broker 去重。
6. **加顺序控制**：max.in.flight=1 或幂等。
7. **加总预算**：delivery.timeout，避免无限重试。
8. **做故障注入**：超时、leader 切换、重复、乱序。

### 7.4 决策表

| 场景 | 建议 | 理由 |
|---|---|---|
| 日志/指标可丢 | acks=0/1，少重试 | 吞吐优先 |
| 订单/支付不能丢 | acks=all + min.insync>=2 + 幂等 | 可靠性优先 |
| 顺序敏感 | max.in.flight=1 或幂等 | 防重试乱序 |
| 低延迟 | linger=0，batch 小 | 不等待 |
| 高吞吐 | linger 5–100ms，batch 大 | 摊薄成本 |
| 跨系统 exactly-once | 事务 + 幂等消费/Outbox | Producer 幂等不够 |

---

## 8. 练习

**基础**

1. 把 `batch.size` 改成 1，观察 batch 数和发送耗时。
2. 把 `linger.ms` 改成 1000，观察 `poll` 前后的 ready 行为。
3. 把 `buffer.memory` 改小，制造 `producer buffer full`。

**进阶**

1. 实现 `delivery.timeout.ms` 总预算，超过后不再重试。
2. 实现错误分类：只重试 `BrokerUnavailable`，不重试 `OutOfOrderSequence`。
3. 实现压缩：batch 发送前做简单 RLE/字典编码，比较字节数。
4. 实现多 broker/leader 切换：失败后刷新 metadata 再重试。

**挑战**

1. 设计一个 20 万条/秒、p99 50ms、不能丢的 producer 配置：batch/linger/acks/retries/in-flight/压缩，并说明每项的依据。
2. 比较 Kafka 幂等 producer、事务 producer、业务 Outbox 三者的去重边界。
3. 写一页设计说明：如果 producer 重启后 PID 变了，如何保证跨会话不重复？

---

## 9. 自测题

<details>
<summary>点击展开答案</summary>

1. **问题**：`batch.size` 和 `linger.ms` 分别控制什么？如何取舍？
   **答案**：`batch.size` 控制单批最大字节，`linger.ms` 控制最多等多久凑批。 batch 大/linger 长 -> 吞吐高、延迟高、内存高；反之延迟低、请求多。按 p99 延迟和吞吐压测选。

2. **问题**：`acks=0/1/all` 各承诺什么？
   **答案**：0 不等确认，可能丢；1 等 leader 写入，leader 故障/未复制会丢；all 等 ISR 都复制，配合 min.insync.replicas 更可靠，但延迟高、ISR 不足会失败。

3. **问题**：为什么重试会重复？
   **答案**：请求超时不代表 broker 没写入；broker 可能已 append 但 ack 丢失，producer 重试后再次 append。没有幂等时无法区分重试和新消息。

4. **问题**：为什么重试会乱序？
   **答案**：多个 in-flight 请求时，后发的 batch 可能先成功；前一批重试后到达，broker 顺序变成后、前。max.in.flight=1 或幂等 producer 可以避免。

5. **问题**：PID + sequence 如何去重？
   **答案**：producer 启动拿 PID/epoch，每个 partition 维护递增 sequence；batch 带起始 sequence。broker 记录最后 sequence，重复范围返回上次 offset，不重复写；跳号/乱序抛 OutOfOrderSequence。

6. **问题**：幂等 producer 能跨重启去重吗？
   **答案**：不能。重启后 PID/epoch 变化，broker 认为是新 producer；跨会话需要业务幂等键/事务/去重表。

7. **问题**：buffer.memory 满了会怎样？
   **答案**：`send()` 阻塞最多 `max.block.ms`，仍不够则抛 `BufferExhaustedException`；这是背压，防止 OOM。要监控 buffer 使用率并处理发送变慢。

8. **问题**：`delivery.timeout.ms`、`request.timeout.ms`、`retries` 的关系？
   **答案**：delivery.timeout 是总预算（含 linger、请求、重试、backoff）；request.timeout 是单次请求；retries 是次数上限。只调大 retries 可能被 delivery.timeout 截断，三者要一起配。

</details>

---

## 10. 模式卡片

```text
模式名称：按目标攒批 + 双阈值发送
解决什么问题：高吞吐发送，同时控制延迟和内存。
核心机制：每个 partition 一个 batch 队列；batch.size 满或 linger.ms 到期发送；
          buffer.memory 有界，满了背压。
代价/限制：batch/linger 要压测；buffer 满会阻塞/失败；热 partition 内存集中。
不适用场景：极低延迟单条；无界缓冲。
一个最小例子：5 条记录 -> 2 个 batch -> flush -> broker 5 条。
```

```text
模式名称：PID + sequence 幂等
解决什么问题：网络超时/重试导致的重复写入。
核心机制：producer 拿 PID/epoch；每 partition sequence 按记录数递增；
          batch 带起始 sequence；broker 记录最后 sequence，重复返回上次 offset。
代价/限制：只跨单会话；重启 PID 变化；需要 acks=all/retries 配合；
          跳号/乱序会抛异常。
不适用场景：跨会话/跨系统 exactly-once；需要业务幂等/事务/Outbox。
一个最小例子：batch seq=0 写成功 -> ack 丢 -> 重试 seq=0 -> broker 返回 duplicate，不重复写。
```

---

## 11. 下次预习

- **Day 24 · Kafka Consumer Group：重平衡与位移**。
- 带着三个问题读：
  1. `JoinGroup` / `SyncGroup` 如何分配 partition？generation 的作用是什么？
  2. eager 与 cooperative rebalance 的差别？为什么 cooperative 更少停顿？
  3. `__consumer_offsets` 如何保存 committed offset？重复消费发生在哪些窗口？
- 回看本文的 2.2 和 3.5：producer 的 batch/sequence 解决“写进去不重复”，consumer 的 offset/generation 解决“读出来不重复/不丢”，两端的边界不同。

---

## 参考资料

- Kafka 官方文档：[Producer Configs](https://kafka.apache.org/documentation/#producerconfigs)、[Message Delivery Semantics](https://kafka.apache.org/documentation/#semantics)、[Design](https://kafka.apache.org/documentation/#design)（访问日期 2026-12-04）。
- Kafka 源码：`clients/src/main/java/org/apache/kafka/clients/producer/RecordAccumulator.java`、`ProducerBatch.java`、`Sender.java`、`internals/TransactionManager.java`（访问日期 2026-12-04）。
- Kafka 源码：[RecordAccumulator.java](https://github.com/apache/kafka/blob/trunk/clients/src/main/java/org/apache/kafka/clients/producer/RecordAccumulator.java)、[Sender.java](https://github.com/apache/kafka/blob/trunk/clients/src/main/java/org/apache/kafka/clients/producer/Sender.java)。
- Confluent 博客：[Exactly-once Semantics in Apache Kafka](https://www.confluent.io/blog/exactly-once-semantics-are-possible-heres-how-apache-kafka-does-it/)（访问日期 2026-12-04）。
- 本仓库：[W4 primer](../00-primer.md)、[Day 22 Kafka 日志](../day-022-kafka-log/README.md)；Day 27 可靠投递（待生成）。
- 本课代码：[src/](code/src/)、[tests/](code/tests/)、[main.cpp](code/main.cpp)、[CMakeLists.txt](code/CMakeLists.txt)。
