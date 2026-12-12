---
day: "27"
title: "可靠投递：至少一次、幂等与 Outbox"
tool: "消息可靠性模式复盘"
source:
  - "本课 code/src/store.cpp：orders + outbox + inbox 的原子写"
  - "本课 code/src/outbox_publisher.cpp：publish 与 mark published 的崩溃窗口"
  - "本课 code/src/consumer.cpp：poll -> apply -> ack、重试、死信"
  - "Kafka 文档：Producer idempotence、Transactions、read_committed"
  - "Debezium Outbox Event Router：CDC 驱动 Outbox"
  - "Pat Helland, Life Beyond Distributed Transactions；Saga 模式"
patterns:
  - "Transactional Outbox"
  - "Idempotent Consumer + Inbox/Dedup 表"
  - "At-least-once + 幂等效果"
  - "重试/退避/死信"
  - "CDC 驱动 Outbox"
  - "Saga 补偿"
prerequisites:
  - "Day 23 Kafka Producer：重试/幂等"
  - "Day 24 Consumer Group：offset/重复"
  - "W4 primer：至少一次、恰好一次"
  - "本地事务、唯一索引、CDC 的基本概念"
estimated_minutes: 120
primary_language: "C++20"
secondary_language: "Rust"
---

# Day 27 · 可靠投递：至少一次、幂等与 Outbox

> **一句话结论**：消息队列通常只能保证**至少一次**；「恰好一次」不是 broker 的单点承诺，而是 **本地事务 + Outbox + 至少一次投递 + 消费端幂等/去重** 的端到端工程。传输层可以重复，业务效果必须只生效一次。

---

## 0. 本次问题

订单服务要发「订单已创建」事件，积分服务消费后加积分：

- 本地事务提交成功，消息没发出去，怎么办？
- 消息发了两次，积分会不会加两次？
- 消费端处理成功但 ack 前崩溃，重启后会不会重复？
- 先 ack 再处理，会不会丢？
- `enable.idempotence=true` 或 Kafka 事务能保证业务 exactly-once 吗？
- 重试到什么时候放弃？死信队列怎么用？

六个问题对应六组机制：

1. **Transactional Outbox**：业务数据和待发消息同一本地事务；
2. **At-least-once relay**：发布可能重复，但不会漏；
3. **Idempotent Consumer**：inbox/dedup 表与业务效果同一事务；
4. **Ack after apply**：处理成功再 ack，失败重试；
5. **Retry/DLQ**：可重试/不可重试/毒消息分开；
6. **Saga/补偿**：跨服务最终一致，不靠全局事务。

---

## 0.5 先建立直觉

### 一句话直觉

> **可靠投递像寄重要文件：邮局可能送两次，但不能丢。**
>
> 你在发件箱（Outbox）里放一份副本，和业务单据同一个抽屉、同一把锁；快递员（relay）从发件箱取件，可能因为“取了件还没盖章”而再取一次。收件方（consumer）有一本签收簿（inbox），同一个单号只登记一次——快递送两次没关系，业务只生效一次。

### 生活类比

| 可靠投递里的东西 | 生活里的东西 | 为什么像 |
|---|---|---|
| 业务表 orders | 订单台账 | 业务事实 |
| outbox 表 | 发件箱 | 和订单同一事务写入 |
| relay/publisher | 快递员 | 从发件箱取件、送 broker |
| broker | 邮局 | 至少一次投递 |
| message id | 快递单号 | 幂等键 |
| consumer inbox | 签收簿 | 同一个单号只登记一次 |
| apply + inbox | 签收 + 记账 | 同一事务 |
| ack | 回执 | 处理成功才回 |
| retry | 再送 | 可重试错误 |
| DLQ | 疑难件柜 | 毒消息/超过重试 |
| CDC | 自动抄发件箱 | 从 binlog 读变更 |
| Saga | 多段接力 + 取消 | 跨服务补偿 |

### 只需要记住三个词

1. **Outbox**：业务数据和「要发的消息」同一本地事务，解决“业务成功、消息没发”。
2. **Inbox/Dedup**：消费端用消息唯一键去重，和业务效果同一事务，解决“消息重复”。
3. **至少一次**：传输层可以重复；**恰好一次效果**靠幂等，不靠祈祷。

### 第一遍可以先跳过

- Kafka 事务的 `transactional.id`、`read_committed`、`abort` 索引；
- Debezium Outbox Event Router 的配置；
- Saga 的补偿状态机；
- 本文第 6 节的 C++ 实现和基准代码。

第一遍只读：**0.5、1、2、4、5**，能画出「业务事务 + Outbox → relay → broker → consumer inbox → ack」的图，并能回答“哪一步崩溃会重复/丢”，就够了。

### 先看三个窗口

```text
窗口 A：DB 提交成功，publish 失败
  -> 没发出去 -> 丢
  -> Outbox 解决：消息和业务同一事务

窗口 B：publish 成功，mark published 失败
  -> relay 重发 -> 重复
  -> consumer dedup 解决

窗口 C：apply 成功，ack 失败
  -> broker 重投 -> 重复
  -> consumer dedup 解决

窗口 D：ack 成功，apply 失败
  -> 丢
  -> 绝不能先 ack 后 apply
```

---

## 1. 设计背景：约束从哪里来

### 1.1 三种投递语义

| 语义 | 生产者 | 消费者 | 结果 |
|---|---|---|---|
| at-most-once | 发一次，不重试 | 先 ack 再处理 | 可能丢，不重复 |
| at-least-once | 重试直到成功 | 处理成功再 ack | 不丢，可能重复 |
| exactly-once | 事务/幂等 | 事务/幂等 | 端到端只生效一次 |

大多数 MQ 的默认是 at-least-once。Exactly-once 不是“broker 保证只发一次”，而是“重复被端到端消除”。

### 1.2 为什么本地事务和消息不能天然一致

业务 DB 和消息 broker 是两个系统：

```text
BEGIN;
UPDATE orders SET status='created';
COMMIT;
publish(message);   // 可能失败/进程崩溃
```

没有分布式事务时，只能：

- 先发消息再提交 DB -> 消息可能指向不存在的订单；
- 先提交 DB 再发消息 -> DB 成功、消息失败（丢）；
- 两阶段提交 -> 复杂、性能差、很多 MQ 不支持。

Outbox 把「发消息」变成「写本地表」，把跨系统问题变成单库事务问题。

### 1.3 为什么 relay 还会重复

relay 的步骤：

```text
读 outbox 未发布行
publish 到 broker
mark published
```

如果 publish 成功、mark 失败（进程崩溃/DB 超时），下次还会读到同一行，再 publish 一次。这是**至少一次**，不是 bug；消费端必须幂等。

### 1.4 为什么 consumer 还会重复

consumer 的步骤：

```text
poll message
apply 业务（写 DB）
ack
```

如果 apply 成功、ack 失败，broker 会重投；消费端必须用 inbox/dedup 把重复收敛。

### 1.5 为什么不能先 ack 再 apply

```text
poll -> ack -> apply（崩溃）
```

消息已经 ack，broker 不会重投；apply 没执行 -> 丢。可靠性要求 **apply 成功后再 ack**。

### 1.6 幂等键怎么选

幂等键要满足：

- **全局唯一**：同一业务事件重复投递时键相同；
- **稳定**：重试/重放不变；
- **可索引**：能作为唯一索引/主键；
- **有界**：去重表能按时间清理，不能无限增长。

常见选择：

- 事件 ID（UUID/ULID）；
- `(aggregate_id, version)`；
- `(business_type, business_id, event_type)`；
- Outbox 行 ID。

不要用「消息内容 hash」：内容可能合法地重复（两笔相同金额的订单）。

### 1.7 关键约束

| 约束 | 具体表现 | 对设计的影响 |
|---|---|---|
| 丢 | DB 成功、消息失败 | Outbox |
| 重复 | relay 重发、ack 失败 | Inbox/dedup |
| 顺序 | 同一业务键要有序 | 分区键/单分区 |
| 延迟 | relay 轮询 | CDC/长轮询 |
| 清理 | 去重表增长 | TTL/分区/归档 |
| 毒消息 | 永远失败 | 重试上限 + DLQ |
| 跨服务 | 无法全局事务 | Saga/补偿 |

### 1.8 三个真实失败模式

**失败模式 1：只加 Outbox，不加消费幂等。**

relay 重发后积分加两次；Outbox 只解决“发不出去”，不解决“发两次”。

**失败模式 2：先 ack 再处理。**

消费者崩溃时消息已删，业务没执行；这是丢消息，不是重复。

**失败模式 3：dedup 表和业务效果不在同一事务。**

业务写成功、dedup 写失败 -> 重投再写一次；dedup 写成功、业务失败 -> 重投被误判重复 -> 丢。必须原子。

---

## 2. 架构与数据流

### 2.1 Outbox + relay + consumer

```mermaid
flowchart LR
    A[业务服务] -->|同一事务| DB[(orders + outbox)]
    DB --> R[Relay/CDC]
    R -->|publish 至少一次| MQ[(Broker)]
    MQ --> C[Consumer]
    C -->|apply + inbox 同一事务| DB2[(业务投影 + inbox)]
    C -->|成功| ACK[ack]
    ACK --> MQ
```

### 2.2 业务事务

```mermaid
sequenceDiagram
    participant App
    participant DB
    App->>DB: BEGIN
    App->>DB: INSERT order
    App->>DB: INSERT outbox(event)
    App->>DB: COMMIT
    Note over App,DB: 订单和事件要么都成功，要么都失败
```

### 2.3 relay 的崩溃窗口

```mermaid
sequenceDiagram
    participant R as Relay
    participant DB as Outbox
    participant MQ as Broker
    R->>DB: SELECT unpublished
    R->>MQ: publish(event)
    alt mark published 失败/崩溃
        R->>DB: 仍 unpublished
        R->>MQ: 下次再 publish（重复）
    else 成功
        R->>DB: mark published
    end
```

### 2.4 consumer 的 apply + inbox

```mermaid
sequenceDiagram
    participant C as Consumer
    participant DB as Business DB
    participant MQ as Broker
    MQ-->>C: message(id, key, payload)
    C->>DB: BEGIN
    C->>DB: INSERT inbox(id)（唯一键）
    alt 已存在
        C->>DB: ROLLBACK / 视为重复
        C->>MQ: ack
    else 首次
        C->>DB: UPDATE projection
        C->>DB: COMMIT
        C->>MQ: ack
    end
```

### 2.5 关键对象

| 对象 | 职责 | 生命周期 |
|---|---|---|
| `orders` | 业务事实 | 业务 |
| `outbox` | 待发事件 | 发布后清理/归档 |
| relay/publisher | 读 outbox、publish、mark | 常驻 |
| broker | 至少一次投递 | 消息 |
| `inbox`/dedup | 消费幂等键 | 去重窗口 |
| consumer | poll/apply/ack/retry/DLQ | 常驻 |
| `projection` | 消费端业务视图 | 业务 |
| DLQ | 毒消息/超限消息 | 人工处理 |

### 2.6 五条不变量

1. **业务写和 outbox 写同一事务。**
2. **apply 和 inbox 写同一事务。**
3. **apply 成功后才 ack。**
4. **relay 可以重复发布，consumer 必须幂等。**
5. **毒消息有重试上限和 DLQ，不无限阻塞。**

---

## 3. 源码/模式关键路径

### 3.1 `Store::create_order`

```cpp
bool Store::create_order(order_id, amount, message_id, payload, now) {
    if (orders_.count(order_id)) return false;
    orders_[order_id] = Order{amount, 0};
    outbox_[message_id] = OutboxRow{message_id, order_id, payload, false, now};
    return true;
}
```

真实实现：

```sql
BEGIN;
INSERT INTO orders(...) VALUES (...);
INSERT INTO outbox(id, aggregate_id, payload, created_at)
VALUES (?, ?, ?, ?);
COMMIT;
```

关键：同一连接、同一事务；不要先 commit 订单再 insert outbox。

### 3.2 `OutboxPublisher::publish_once`

```cpp
for (const OutboxRow& row : store_.unpublished()) {
    broker_.publish(Message{row.id, row.aggregate_id, row.payload});
    if (crash_after_publish_) throw PublisherCrash();
    store_.mark_published(row.id);
}
```

崩溃窗口：publish 后、mark 前。下次重发，consumer 靠 id 去重。

### 3.3 `Store::apply`

```cpp
bool Store::apply(order_id, message_id, amount) {
    if (inbox_.count(message_id)) return false;  // 重复
    auto it = orders_.find(order_id);
    if (it == orders_.end()) throw std::runtime_error("order not found");
    inbox_.insert(message_id);
    it->second.projection += amount;
    applied_ids_.push_back(message_id);
    return true;
}
```

真实实现用 `inbox(message_id PRIMARY KEY)` + 业务更新同一事务：

```sql
BEGIN;
INSERT INTO inbox(message_id) VALUES (?);  -- 唯一键冲突 -> 重复
UPDATE projection SET total = total + ? WHERE order_id = ?;
COMMIT;
```

如果唯一键冲突，回滚/忽略；如果业务更新失败，回滚 inbox。

### 3.4 `Consumer::process_next`

```cpp
auto message = broker_.poll();
try {
    bool applied = store_.apply(message->key, message->id, amount);
    broker_.ack(message->id);
    return applied ? Processed : Duplicate;
} catch (...) {
    // 不 ack，重试；超过上限 -> DLQ
}
```

顺序必须是 **apply -> ack**，不能反过来。

### 3.5 CDC 替代轮询

Outbox relay 可以：

- 轮询 `outbox` 表（简单，延迟 = poll interval）；
- 用 CDC（Debezium/binlog）监听 outbox 表变更（低延迟，少查询）；
- 事务日志 tailing（如 DynamoDB Streams、Postgres logical replication）。

CDC 的 outbox event router 会把行变更转成消息；仍然可能重复，consumer 仍需幂等。

### 3.6 Kafka 事务能保证什么

Kafka 事务：

- producer 的多次写原子提交/abort；
- `read_committed` 消费者只读已提交；
- 配合幂等 producer 消除 producer 重试重复；
- 但**不覆盖业务 DB 的副作用**。

端到端 exactly-once 还需要：

- 业务 DB 事务 + outbox；
- consumer 的 inbox/dedup；
- 或者 Kafka Streams 的 `process` + 状态存储 + 事务。

### 3.7 重试与死信

重试策略：

- 可重试：网络超时、DB 死锁、限流 -> 指数退避 + 抖动；
- 不可重试：参数非法、业务规则拒绝 -> 直接 DLQ/告警；
- 毒消息：重试上限（如 3/5/10 次）后 DLQ，人工处理；
- 顺序敏感：重试不能阻塞同分区后续消息，或接受阻塞。

### 3.8 Saga/补偿

跨服务（订单、库存、支付）无法用一个本地事务：

- 每个服务本地事务 + 发事件；
- 失败时执行补偿（取消库存、退款）；
- 补偿必须幂等；
- Saga 不是 ACID，最终一致；中间状态要可观测。

### 3.9 配置/设计地图

| 设计项 | 建议 | 代价 |
|---|---|---|
| Outbox 表 | 与业务同库、同事务 | 表增长、清理 |
| relay | 轮询/CDC | 延迟/复杂度 |
| 消息键 | `aggregate_id`/分区键 | 顺序与并行取舍 |
| inbox | 唯一键 + 业务同事务 | 去重表增长 |
| 去重窗口 | TTL/分区/归档 | 过期后重复风险 |
| 重试 | 指数退避 + 抖动 | 延迟 |
| DLQ | 重试上限 + 告警 | 人工处理 |
| 事务 | Kafka 事务/本地事务 | 边界有限 |

---

## 4. 关键设计技巧

### 技巧 1：Outbox 与业务同事务

- **做法**：业务表和 outbox 表在同一 DB、同一事务写入。
- **为什么有效**：把跨系统问题变成单库原子问题；不会“业务成功、消息没写”。
- **代价**：outbox 表增长；relay 额外读；DB 写放大。
- **适用边界**：业务有本地事务；消息最终一致。

### 技巧 2：relay 至少一次

- **做法**：读未发布 -> publish -> mark；崩溃后重发。
- **为什么有效**：不丢；重复交给 consumer 幂等。
- **代价**：重复；需要 mark 的成功判定。
- **适用边界**：所有 outbox relay；不要追求 relay 只发一次。

### 技巧 3：Consumer inbox + 业务同事务

- **做法**：`inbox(message_id PRIMARY KEY)` 和业务更新同一事务。
- **为什么有效**：重复消息唯一键冲突，业务不重复；业务失败回滚 inbox。
- **代价**：inbox 表增长；唯一键冲突处理；跨库时无法同事务。
- **适用边界**：消费端有本地 DB；跨库用幂等键+补偿。

### 技巧 4：apply then ack

- **做法**：业务成功/重复判定后再 ack。
- **为什么有效**：不会丢；失败会重投。
- **代价**：重复；需要幂等。
- **适用边界**：所有 at-least-once consumer。

### 技巧 5：重试分类 + DLQ

- **做法**：可重试退避，不可重试/超限进 DLQ。
- **为什么有效**：毒消息不阻塞分区；可观测/可人工处理。
- **代价**：DLQ 需要工具/告警；顺序可能受影响。
- **适用边界**：所有生产 consumer。

### 技巧 6：CDC 驱动 outbox

- **做法**：binlog/CDC 监听 outbox 表，转消息。
- **为什么有效**：低延迟、少轮询；与业务事务解耦。
- **代价**：CDC 组件/延迟/重复；仍需 consumer 幂等。
- **适用边界**：大规模、低延迟；有 CDC 基础设施。

---

## 5. 反例与边界

| 看起来对的用法 | 实际问题 | 正确做法 |
|---|---|---|
| 先 commit 订单再 publish | publish 失败 -> 丢 | Outbox 同事务 |
| publish 成功就认为只发一次 | mark 失败 -> 重复 | consumer 幂等 |
| 先 ack 再 apply | apply 失败 -> 丢 | apply 后 ack |
| dedup 与业务不同事务 | 一个成功一个失败 -> 重复/丢 | 同事务/唯一键 |
| 用消息内容 hash 做幂等键 | 合法重复内容被误判 | 事件 ID/业务版本 |
| 去重表永不清理 | 无限增长 | TTL/分区/归档 |
| 无限重试毒消息 | 阻塞分区 | 上限 + DLQ |
| 认为 Kafka 事务=业务 exactly-once | 业务副作用不在事务里 | Outbox + inbox |
| Saga 补偿不幂等 | 补偿重复执行 | 幂等补偿 |
| relay 轮询无锁多实例 | 同一行重复发布 | 行锁/leader/CDC |

### 压力下会发生什么

- **relay 积压**：outbox 表增长；发布延迟；需要多 relay/分区。
- **consumer 慢**：重试/重复增加；inbox 增长；lag 上升。
- **毒消息**：分区阻塞；DLQ/跳过策略。
- **DB 故障**：outbox 写失败 -> 业务回滚；consumer apply 失败 -> 重试。
- **重复风暴**：relay 重启/网络抖动；幂等表压力。
- **去重表过期**：老消息重放可能重复；窗口要覆盖最大重投延迟。
- **跨库**：inbox 和业务不在一个库，无法同事务；用幂等键+补偿/去重服务。

---

## 6. 最小实现（C++20）

> 目标：把「业务+outbox 原子写、relay 至少一次、consumer inbox 去重、apply 后 ack、重试/DLQ」做成能跑、能测、能破坏的小系统。不是生产框架，但每条不变量都有测试。

### 6.1 文件与结构

```text
day-027-reliable-delivery/
├── README.md
└── code/
    ├── CMakeLists.txt
    ├── main.cpp                    # 命令行入口
    ├── demo.cpp                    # outbox/重复/幂等/DLQ 演示
    ├── bench.cpp                   # 5 万订单/发布/消费/去重
    ├── src/
    │   ├── common.hpp              # Message / OutboxRow
    │   ├── store.hpp/.cpp          # orders + outbox + inbox
    │   ├── broker.hpp/.cpp         # 至少一次队列 + DLQ
    │   ├── outbox_publisher.hpp/.cpp # relay + 崩溃注入
    │   └── consumer.hpp/.cpp       # apply/ack/retry/DLQ
    └── tests/
        ├── test_support.hpp/.cpp
        ├── test_registry.cpp       # 14 个用例
        └── tests_delivery.cpp      # outbox/幂等/重试/顺序
```

职责边界：`Store` 只管事务内数据；`Broker` 只管至少一次队列；`OutboxPublisher` 只管 relay；`Consumer` 只管 apply/ack/retry。所有文件低于 600 行（最大 `tests_delivery.cpp` 195 行）。

### 6.2 业务 + outbox

```cpp
bool Store::create_order(order_id, amount, message_id, payload, now) {
    if (orders_.count(order_id)) return false;
    orders_[order_id] = Order{amount, 0};
    outbox_[message_id] = OutboxRow{message_id, order_id, payload, false, now};
    return true;
}
```

### 6.3 relay 崩溃

```cpp
for (const OutboxRow& row : store_.unpublished()) {
    broker_.publish(Message{row.id, row.aggregate_id, row.payload});
    if (crash_after_publish_) throw PublisherCrash();
    store_.mark_published(row.id);
}
```

### 6.4 consumer 幂等

```cpp
if (inbox_.count(message_id) != 0) return false;
auto it = orders_.find(order_id);
if (it == orders_.end()) throw std::runtime_error("order not found");
inbox_.insert(message_id);
it->second.projection += amount;
applied_ids_.push_back(message_id);
return true;
```

### 6.5 重试/DLQ

```cpp
catch (const std::exception&) {
    if (++attempts_[id] > max_retries_) {
        broker_.dead_letter(id);
        return DeadLettered;
    }
    return Retry;  // 不 ack，消息留在队列
}
```

### 6.6 运行

```bash
cd step1/week-04-messaging/day-027-reliable-delivery/code
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

其他入口：

```bash
./build/delivery_demo --demo
./build/delivery_demo --bench
./build/delivery_demo --list
./build/delivery_demo --case crash_after_apply
```

### 6.7 预期输出（节选）

```text
== 1. 业务事务 + Outbox ==
  orders=1，outbox=1，unpublished=1

== 2. publish 后崩溃 -> 重复发布 ==
  crash: publisher crashed after publish，broker pending=1
  仍 unpublished=1，重发...
  broker pending=2

== 3. consumer 幂等 ==
  message 1 -> status=Processed，projection=30
  message 2 -> status=Duplicate，projection=30
  processed=1 duplicates=1 inbox=1

== 4. 重试与死信 ==
  attempt 1 -> Retry
  attempt 2 -> Retry
  attempt 3 -> DeadLettered
  DLQ=1
```

### 6.8 14 个用例

| 组 | 用例 | 验证的不变量 |
|---|---|---|
| Outbox | `outbox_atomic` | 订单和 outbox 同时写 |
| Outbox | `outbox_publish` | 发布后 mark |
| Outbox | `outbox_crash_duplicate` | publish 后崩溃 -> 重复 -> 去重 |
| Consumer | `consumer_apply` | 首次应用 |
| Consumer | `consumer_duplicate` | 重复消息不重复生效 |
| Consumer | `consumer_ack` | apply 后 ack |
| 重试 | `transient_retry` | 临时失败重试成功 |
| 重试 | `poison_dlq` | 超限进 DLQ |
| 崩溃 | `crash_after_apply` | apply 后 ack 前崩溃 -> 重投去重 |
| 顺序 | `ordering` | 同 key 顺序保持 |
| 去重 | `inbox_window` | 去重键保留、只生效一次 |
| 指标 | `metrics` | processed/duplicates/DLQ |
| 多订单 | `multi_order` | 不同订单独立投影 |
| 异常 | `missing_order_dlq` | 找不到订单 -> 重试/死信 |

### 6.9 基准（本机实测）

环境：Windows 11 + MinGW-w64 g++ 15.2，Release（`-O2`），单线程。

| 实验 | 结果 |
|---|---|
| 5 万条 create_order | 26.7ms；outbox 5 万 |
| 5 万条 publish | 15.8ms |
| 5 万条 consume | 29.1ms |
| 1 万条重复去重 | 3.6ms |

数字只说明量级；真实系统还要加上 DB 事务、网络、序列化、CDC 和索引开销。

### 6.10 三个实现坑

1. **dedup 表和业务不在同一事务。** 第一版先写业务再写 inbox，业务成功、inbox 失败 -> 重投再写一次；正确是同一事务/唯一键，失败一起回滚。
2. **把“找不到订单”当重复直接 ack。** 第一版 `apply` 返回 false，consumer 当 duplicate ack；订单还没同步时会丢。应抛错重试/进 DLQ。
3. **publish 后 mark 失败没有重复测试。** 只测正常路径会以为 Outbox 只发一次；必须注入 publish 后崩溃，验证 consumer 去重。

### 6.11 生产化缺口

这个实现刻意省略了：

1. **真实 DB 事务/唯一索引**：内存 map 模拟原子性；
2. **多实例 relay 的行锁/leader**：可能重复发布；
3. **CDC**：轮询 outbox；
4. **消息顺序/分区**：单队列；
5. **指数退避/抖动**：立即重试；
6. **DLQ 工具/告警**：只记录；
7. **去重表清理/TTL**：永不清理；
8. **跨库/跨服务**：单进程；
9. **Saga 补偿**：只讲模式，未实现；
10. **监控**：outbox lag、重复率、DLQ、重试次数。

这些缺口不影响本课的核心不变量，但在生产环境里，每一个都可能变成事故。

---

## 7. 如何借鉴到自己的项目

### 7.1 可以复用的模式

- **Transactional Outbox**：业务和消息同事务。
- **At-least-once relay**：允许重复，不丢。
- **Idempotent Consumer + Inbox**：唯一键去重。
- **apply then ack**：不丢。
- **重试分类 + DLQ**：毒消息隔离。
- **CDC 驱动 Outbox**：低延迟。
- **Saga 补偿**：跨服务最终一致。

### 7.2 接口清单

```text
[ ] 业务写和 outbox 是否同一事务？
[ ] relay 是否可能重复？consumer 是否幂等？
[ ] 幂等键是否唯一/稳定/可索引？
[ ] inbox 和业务效果是否同一事务？
[ ] 是否 apply 成功后才 ack？
[ ] 重试是否分类/退避/有上限？
[ ] 毒消息是否进 DLQ/告警？
[ ] 去重表是否有 TTL/归档？
[ ] 消息键是否保证需要的顺序？
[ ] 跨服务失败是否有补偿/Saga？
```

### 7.3 迁移步骤

1. **先做 Outbox**：业务+消息同事务。
2. **加 relay**：轮询/CDC，允许重复。
3. **加 consumer inbox**：唯一键+业务同事务。
4. **改 ack 顺序**：apply 后 ack。
5. **加重试/DLQ**：分类、退避、上限。
6. **加监控**：outbox lag、重复率、DLQ。
7. **跨服务**：Saga/补偿。

### 7.4 决策表

| 场景 | 建议 | 理由 |
|---|---|---|
| 本地 DB + 发消息 | Outbox | 避免业务成功、消息丢失 |
| 消费端有 DB | Inbox 唯一键 | 幂等 |
| 消费端无 DB | 去重服务/幂等 API | 跨库 |
| 低延迟 | CDC | 轮询延迟 |
| 高吞吐 | 分区/批量 relay | 单 relay 瓶颈 |
| 顺序 | 同 key 同分区 | 跨分区无序 |
| 毒消息 | 重试上限 + DLQ | 防阻塞 |
| 跨服务 | Saga/补偿 | 无全局事务 |

---

## 8. 练习

**基础**

1. 在 `create_order` 里先写 outbox 再写订单（仍同方法），观察原子性。
2. 让 `publish_once` 在 publish 后崩溃，确认重复发布和 consumer 去重。
3. 把 `max_retries` 改成 0，观察 DLQ 行为。

**进阶**

1. 实现去重表 TTL：超过窗口的 inbox 行清理。
2. 实现指数退避 + 抖动。
3. 实现多实例 relay 的行锁（`SELECT ... FOR UPDATE SKIP LOCKED` 模拟）。
4. 实现 CDC relay：从 outbox 变更日志读，而不是轮询。

**挑战**

1. 设计一个订单/库存/积分的 Saga：每个服务的本地事务、事件、补偿、幂等键。
2. 比较 Outbox、Kafka 事务、Saga 三者的 exactly-once 边界。
3. 写一页设计说明：去重窗口 7 天，但消息可能延迟 10 天重投，怎么办？

---

## 9. 自测题

<details>
<summary>点击展开答案</summary>

1. **问题**：Outbox 解决什么问题？不解决什么？
   **答案**：解决“业务 DB 提交成功、消息没发出去”的丢消息；不解决 relay 重发导致的重复，也不解决 consumer 处理重复，需要 inbox/幂等。

2. **问题**：为什么 relay 会重复发布？
   **答案**：publish 成功、mark published 失败/崩溃，下次还会读到同一行再发一次；这是至少一次，consumer 必须幂等。

3. **问题**：为什么 apply 后才能 ack？
   **答案**：先 ack 后 apply，如果 apply 失败/崩溃，消息已删不会重投 -> 丢。apply 成功后再 ack，失败会重投 -> 至少一次。

4. **问题**：inbox 和业务为什么必须同一事务？
   **答案**：业务成功、inbox 失败 -> 重投再写一次；inbox 成功、业务失败 -> 重投被误判重复 -> 丢。唯一键+同事务保证“效果一次”。

5. **问题**：幂等键怎么选？
   **答案**：全局唯一、稳定、可索引、有界；如事件 ID、`(aggregate_id, version)`、outbox 行 ID。不要用消息内容 hash。

6. **问题**：Kafka 事务能保证业务 exactly-once 吗？
   **答案**：不能单独保证。Kafka 事务只覆盖 Kafka 读写；业务 DB 副作用不在事务里，仍需 Outbox/inbox/幂等。

7. **问题**：毒消息怎么处理？
   **答案**：重试上限 + 指数退避；超过后进 DLQ/告警，人工处理；不要无限重试阻塞分区。

8. **问题**：Saga 和 Outbox 的关系？
   **答案**：Outbox 解决单个服务“业务+消息”的原子性；Saga 解决跨服务的长事务，用本地事务+事件+补偿实现最终一致；补偿也要幂等。

</details>

---

## 10. 模式卡片

```text
模式名称：Transactional Outbox + Idempotent Consumer
解决什么问题：业务成功但消息丢失；消息重复导致业务重复生效。
核心机制：业务表 + outbox 同事务；relay 至少一次发布；consumer inbox 唯一键
          + 业务效果同事务；apply 后 ack。
代价/限制：outbox/inbox 表增长；relay 重复；去重窗口；跨库无法同事务。
不适用场景：无本地事务；无法存去重键；强一致跨服务。
一个最小例子：订单+outbox 提交 -> publish 崩溃 -> 重发 -> consumer 去重 -> 积分只加一次。
```

```text
模式名称：至少一次 + 幂等效果
解决什么问题：MQ 只能保证至少一次，业务不能重复。
核心机制：消息带唯一键；消费端 apply+inbox 同事务；失败重试；超限 DLQ；
          重复消息返回 duplicate 并 ack。
代价/限制：重复仍会发生；去重表成本；窗口外可能重复。
不适用场景：无法定义唯一键；副作用不可幂等。
一个最小例子：同一 message id 投两次 -> 第一次 applied，第二次 duplicate，projection 不变。
```

---

## 11. 下次预习

- **Day 28 · 周复盘：Mini Broker**。
- 带着三个问题读：
  1. append-only segment + offset + consumer + ack 如何组成一个最小 broker？
  2. 哪些可靠性语义可以复用本周的 Outbox/幂等/重试？
  3. 如果让你设计一周后的生产版，最先补哪三个缺口？
- 回看本文的 2.4 和 3.4：Mini Broker 的 ack 也只是“至少一次”，端到端 still 需要幂等。

---

## 参考资料

- Kafka 官方文档：[Transactions](https://kafka.apache.org/documentation/#transactions)、[Producer idempotence](https://kafka.apache.org/documentation/#producerconfigs_enable.idempotence)、[Message Delivery Semantics](https://kafka.apache.org/documentation/#semantics)（访问日期 2026-12-12）。
- Debezium 文档：[Outbox Event Router](https://debezium.io/documentation/reference/stable/transformations/outbox-event-router.html)（访问日期 2026-12-12）。
- Chris Richardson, *Microservices Patterns*：Saga、Transactional Outbox。
- Pat Helland, *Life Beyond Distributed Transactions*（2007）。
- 本仓库：[W4 primer](../00-primer.md)、[Day 23 Kafka Producer](../day-023-kafka-producer/README.md)、[Day 24 Consumer Group](../day-024-consumer-group/README.md)。
- 本课代码：[src/](code/src/)、[tests/](code/tests/)、[main.cpp](code/main.cpp)、[CMakeLists.txt](code/CMakeLists.txt)。
