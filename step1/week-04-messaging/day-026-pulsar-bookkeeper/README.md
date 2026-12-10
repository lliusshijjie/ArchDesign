---
day: "26"
title: "Pulsar：存算分离与 BookKeeper"
tool: "Pulsar 3.x ManagedLedger / BookKeeper / Tiered Storage"
source:
  - "pulsar-broker/src/main/java/org/apache/pulsar/broker/service/persistent/PersistentTopic.java：topic、subscription、publish"
  - "managed-ledger/src/main/java/org/apache/pulsar/managedledger/impl/ManagedLedgerImpl.java：ledger 滚动、cursor、read"
  - "managed-ledger/src/main/java/org/apache/pulsar/managedledger/impl/OpAddEntry.java：addEntry 回调"
  - "managed-ledger/src/main/java/org/apache/pulsar/managedledger/impl/ManagedCursorImpl.java：ack、redelivery、markDelete"
  - "bookkeeper-server/src/main/java/org/apache/bookkeeper/client/LedgerHandle.java：addEntry、LAC、ensemble"
  - "pulsar-broker/src/main/java/org/apache/pulsar/broker/service/persistent/ManagedLedgerOffloader.java：tiered storage"
patterns:
  - "broker 无状态 + BookKeeper 存算分离"
  - "managed ledger 多 ledger 滚动"
  - "ensemble + write/ack quorum"
  - "Position(ledger, entry)"
  - "cursor/ack/redelivery"
  - "tiered storage offload"
prerequisites:
  - "Day 22 Kafka 日志、Day 25 RocketMQ CommitLog"
  - "W4 primer：消息队列的存储/投递语义"
  - "副本、quorum、ledger 的基本概念"
estimated_minutes: 120
primary_language: "C++20"
secondary_language: "Rust"
---

# Day 26 · Pulsar：存算分离与 BookKeeper

> **一句话结论**：Pulsar 把「消息存储」从 broker 拆到 BookKeeper：broker 只负责协议/路由/缓存，消息以 **ledger** 为单位复制到多个 bookie；一个 topic partition 是一串 ledger 的 **managed ledger**，消费者用 `(ledgerId, entryId)` 定位，关闭的 ledger 可以 offload 到对象存储。代价是更多组件、更多网络跳数；收益是独立扩缩容、强复制和分层存储。

---

## 0. 本次问题

订单 topic 每天 1 亿条，保留 7 天，broker 还要能独立扩缩容：

- 为什么 Pulsar 的 broker 不存消息？那消息存在哪？
- 一个 partition 很大，为什么用一串 ledger，而不是一个大文件？
- 3 个 bookie，写成功要等几个？读的时候某个 bookie 挂了怎么办？
- 消费者 ack 一条消息后，为什么还能重投？
- 7 天前的数据怎么下沉到 S3，读的时候还能查到？

五个问题对应五组机制：

1. **存算分离**：broker 无状态，BookKeeper 负责持久化；
2. **ledger**：只追加的 entry 序列，复制到 ensemble；
3. **managed ledger**：topic partition 的逻辑日志，多 ledger 滚动；
4. **cursor/ack**：订阅进度、individual/cumulative ack、redelivery；
5. **tiered storage**：关闭的 ledger offload 到对象存储。

---

## 0.5 先建立直觉

### 一句话直觉

> **Pulsar 像一家“前台 + 异地仓库”的快递公司。**
>
> 前台（broker）只负责收件、贴单、查件，不囤货；货存在多个仓库（bookie），每批货装进一本账（ledger），复制到 3 个仓库，至少 2 个签收才算寄成功。一本账写满就换下一本（managed ledger 滚动）；旧账可以送到更便宜的山洞仓库（tiered storage），前台查旧件时再去山洞取。

### 生活类比

| Pulsar 里的东西 | 生活里的东西 | 为什么像 |
|---|---|---|
| broker | 前台/调度员 | 不存数据，只接单/路由/缓存 |
| bookie | 仓库 | 实际存 ledger |
| ledger | 一本装订好的账 | 只追加，写满换下一本 |
| ensemble | 选中的几个仓库 | 每个 ledger 复制到多个 bookie |
| write quorum | 至少要写几个仓库 | 保证复制 |
| ack quorum | 至少几个仓库签收 | 才算写成功 |
| LAC | 已确认到第几页 | 读者只能读到已确认部分 |
| managed ledger | 一整套账本 | topic partition 的逻辑日志 |
| Position | 第几本账第几页 | `(ledgerId, entryId)` |
| subscription/cursor | 订阅卡/书签 | 每个订阅独立进度 |
| ack | 在订阅卡上划掉 | 标记已处理 |
| redelivery | 没划掉的重新派送 | 至少一次 |
| tiered storage | 山洞仓库 | 冷数据下沉对象存储 |
| offload | 把旧账送走 | 关闭的 ledger 复制到 S3 |

### 只需要记住三个词

1. **ledger**：BookKeeper 的只追加日志单元，复制到 ensemble。
2. **managed ledger**：Pulsar 把多个 ledger 串成 topic partition 的逻辑日志。
3. **Position**：`(ledgerId, entryId)`，跨 ledger 连续定位；cursor 记录消费进度。

### 第一遍可以先跳过

- BookKeeper 的 ensemble change、fencing、LAC 协议细节；
- Pulsar 的 subscription 类型（exclusive/failover/shared/key_shared）实现；
- offload 的 S3 分片/索引格式；
- 本文第 6 节的 C++ 实现和基准代码。

第一遍只读：**0.5、1、2、4、5**，能画出「producer → broker → ledger → bookies → cursor → consumer」的图，并能解释“为什么 broker 可以无状态”，就够了。

### 先和 Kafka/RocketMQ 摆在一起

```text
Kafka：
  broker 存 partition log；副本在 broker 之间复制
  扩容要迁移 partition；存储和计算耦合

RocketMQ：
  broker 存 CommitLog + ConsumeQueue；主从复制
  存储和计算仍在 broker

Pulsar：
  broker 不存消息；BookKeeper bookie 存 ledger
  broker 可以独立扩容；存储按 bookie 扩容
  多一层网络跳数；组件更多
```

Pulsar 的核心取舍是：**用更多组件/网络跳数换独立扩缩容、强复制和分层存储**。

---

## 1. 设计背景：约束从哪里来

### 1.1 为什么存算分离

Kafka/RocketMQ 的 broker 同时负责：

- 协议/连接；
- 路由/元数据；
- 消息存储/复制；
- 消费进度。

问题：

- 存储满了要扩 broker，扩完还要迁移 partition；
- 计算/连接压力和存储压力绑在一起；
- 副本复制走 broker 之间的网络，跨机架/跨区成本高。

Pulsar 拆开：

- broker：协议、路由、缓存、cursor 元数据；
- bookie：ledger 存储/复制；
- 元数据：ZooKeeper/etcd（本课不展开）。

broker 无状态，可以按连接/吞吐扩；bookie 按容量/IO 扩。

### 1.2 为什么用 ledger

BookKeeper 的 ledger 是只追加的 entry 序列：

- 顺序写；
- 复制到 ensemble；
- 写满/关闭后不可变；
- 读按 entry id；
- 关闭后可以 offload。

一个 topic partition 的消息量可能远超单个 ledger，所以 Pulsar 用 managed ledger 串多个 ledger：

```text
topic partition:
  ledger 0: entry 0..999
  ledger 1: entry 0..999
  ledger 2: entry 0..523  (current)
```

消费者看到的是连续 `Position`；内部自动跨 ledger。

### 1.3 为什么需要 quorum

BookKeeper 写一条 entry：

- 选一个 ensemble（如 3 个 bookie）；
- 写到所有 bookie；
- 至少 `ackQuorum` 个成功才返回；
- 读可以从任意副本读。

例如 3 副本、writeQuorum=3、ackQuorum=2：

- 3 个都发；
- 2 个成功即返回；
- 第三个可以稍后追上；
- 一个 bookie 挂了，仍能写/读。

这比“等所有副本”延迟低，比“只等 leader”可靠。

### 1.4 为什么需要 cursor

Pulsar 的订阅（subscription）有自己的 cursor：

- 记录每个 subscription 消费到哪；
- 支持 individual ack（逐条）/cumulative ack（累积）；
- 未 ack 的消息可以 redelivery；
- 多个 subscription 各自独立读同一 topic。

这和 Kafka consumer group 的 committed offset 类似，但 Pulsar 的 ack 粒度更细（单条/累积），且 cursor 存在 broker/BookKeeper 元数据里。

### 1.5 为什么需要 tiered storage

保留 7 天，但 7 天前的数据很少读：

- 全放 bookie 的 SSD/HDD 太贵；
- 关闭的 ledger 不可变，适合对象存储；
- offload 后本地可以删除，读时回源对象存储；
- broker 对消费者透明。

代价：

- offload 有延迟/带宽成本；
- 读冷数据更慢；
- 需要对象存储的可靠性/一致性。

### 1.6 关键约束

| 约束 | 具体表现 | 对设计的影响 |
|---|---|---|
| 吞吐 | 顺序写 ledger | BookKeeper 追加 |
| 可靠 | bookie 会挂 | ensemble + quorum |
| 扩展 | broker/存储独立扩 | 存算分离 |
| 进度 | 多订阅独立 | cursor/ack |
| 重复 | ack 前崩溃 | redelivery/幂等 |
| 成本 | 冷数据多 | tiered storage |
| 延迟 | 多一跳 | broker 缓存/短路径 |
| 运维 | 组件多 | 监控/部署复杂 |

### 1.7 三个真实失败模式

**失败模式 1：broker 当存储用。**

broker 本地磁盘缓存被当作持久化，broker 挂了/迁移就丢；Pulsar 的持久化在 BookKeeper，broker 只是缓存。

**失败模式 2：ack 后立刻删除。**

ack 只表示这个 subscription 处理完；其他 subscription 还要读；retention 要按 cursor/时间，不是单条 ack 立即删。

**失败模式 3：offload 后本地立刻删但对象存储没写完。**

offload 必须确认对象存储成功，再删本地；否则冷数据丢失。

---

## 2. 架构与数据流

### 2.1 组件图

```mermaid
flowchart LR
    P[Producer] --> B[Broker<br/>stateless]
    B --> ML[ManagedLedger]
    ML --> L0[Ledger 0]
    ML --> L1[Ledger 1]
    ML --> L2[Ledger 2 current]
    L0 --> BK[BookKeeper ensemble]
    L1 --> BK
    L2 --> BK
    BK --> B1[Bookie 1]
    BK --> B2[Bookie 2]
    BK --> B3[Bookie 3]
    C[Consumer] --> B
    B --> CUR[Cursor/Subscription]
    ML -.offload.-> TS[(Object Storage)]
    B -.read cold.-> TS
```

### 2.2 写入路径

```mermaid
sequenceDiagram
    participant P as Producer
    participant B as Broker
    participant ML as ManagedLedger
    participant L as Ledger
    participant B1 as Bookie1
    participant B2 as Bookie2
    participant B3 as Bookie3
    P->>B: publish
    B->>ML: addEntry
    ML->>L: append
    L->>B1: write entry
    L->>B2: write entry
    L->>B3: write entry
    B1-->>L: ack
    B2-->>L: ack
    Note over L: ackQuorum=2 -> success
    L-->>ML: Position(ledger,entry)
    ML-->>P: publish ack
```

### 2.3 消费路径

```mermaid
sequenceDiagram
    participant C as Consumer
    participant B as Broker
    participant CUR as Cursor
    participant L as Ledger
    C->>B: subscribe
    B->>CUR: create/reuse cursor
    C->>B: receive
    B->>CUR: read from next position
    CUR->>L: read entries
    L-->>CUR: payloads
    CUR-->>C: entries
    C->>B: ack(position)
    B->>CUR: mark ack/remove pending
```

### 2.4 managed ledger 滚动

```mermaid
stateDiagram-v2
    [*] --> Ledger0: create
    Ledger0 --> Ledger0: append until max entries
    Ledger0 --> Ledger1: roll + close
    Ledger1 --> Ledger1: append
    Ledger1 --> Ledger2: roll + close
    Ledger0 --> Offloaded: offload
    Ledger1 --> Offloaded: offload
    Ledger2 --> Ledger2: current
```

### 2.5 关键对象

| 对象 | 职责 | 生命周期 |
|---|---|---|
| `Broker` | 协议、路由、缓存、cursor 元数据 | 进程 |
| `ManagedLedger` | topic partition 的逻辑日志 | topic |
| `Ledger` | 一段只追加 entry | ledger |
| `Bookie` | 实际存储/复制 | 节点 |
| `BookKeeper` | ensemble、quorum、ledger 管理 | 集群 |
| `Cursor` | 订阅进度、pending/ack | subscription |
| `TieredStorage` | 关闭 ledger 的对象存储 | 冷数据 |
| `Position` | `(ledgerId, entryId)` | 消息位置 |

### 2.6 五条不变量

1. **ledger 一旦关闭不可变。**
2. **写成功至少 ackQuorum 个 bookie 确认。**
3. **读可以从任意副本回退。**
4. **Position 在 managed ledger 内单调。**
5. **offload 成功后才能删本地。**

---

## 3. 源码关键路径（Pulsar 3.x）

### 3.1 `PersistentTopic.publishMessage`

`PersistentTopic` 负责：

1. 校验消息；
2. 找到/创建 managed ledger；
3. `addEntry` 到当前 ledger；
4. 返回 `MessageId`（ledgerId, entryId）；
5. 处理 producer 的幂等/事务。

简化：

```java
public void publishMessage(ByteBuf headersAndPayload, PublishContext callback) {
    ledger.addEntry(headersAndPayload, callback);
}
```

### 3.2 `ManagedLedgerImpl.asyncAddEntry`

`ManagedLedgerImpl`：

- 当前 ledger `currentLedger`；
- 达到 `maximumRolloverTime`/`maxEntriesPerLedger` 后 roll；
- 调用 `OpAddEntry` 写 BookKeeper；
- 写成功后更新 `lastConfirmedEntry`；
- 回调 producer。

### 3.3 `LedgerHandle.addEntry`

BookKeeper 客户端：

- ledger 有 ensemble（bookie 列表）；
- `addEntry` 向 ensemble 写；
- 等 `ackQuorum` 个确认；
- 返回 `entryId`；
- `LAC`（last add confirmed）告诉读者哪些 entry 已确认。

### 3.4 `ManagedCursorImpl`

Cursor 负责：

- `readPosition`：下一条要读的位置；
- `markDeletePosition`：已累积 ack 的位置；
- `individualDeletedMessages`：逐条 ack 的区间；
- `redeliver`：未 ack 的消息重新投递；
- cursor 持久化到 metadata/ledger。

Pulsar 的 ack：

- individual ack：只标记某条；
- cumulative ack：标记到某条之前全部；
- negative ack：触发重投。

### 3.5 `ManagedLedgerOffloader`

Tiered storage：

- 关闭的 ledger 触发 offload；
- 读 ledger entry -> 上传对象存储；
- 记录 offload 元数据（bucket/prefix/ledger）；
- 本地删除后，读路径回源对象存储。

### 3.6 BookKeeper 复制

- ledger 创建时选 ensemble；
- 写 entry 到 ensemble；
- ack quorum 成功即返回；
- bookie 故障 -> ensemble change（替换 bookie）；
- LAC 推进 -> 读者可见；
- fencing 防止旧 ledger owner 继续写。

### 3.7 订阅类型

- **Exclusive**：一个 consumer；
- **Failover**：主备；
- **Shared**：多 consumer 轮询；
- **Key_Shared**：按 key 分给 consumer。

本课只实现 cursor 的 receive/ack/redeliver，不实现订阅类型。

### 3.8 配置地图

| 配置 | 默认 | 作用 | 调大的代价 |
|---|---|---|---|
| `managedLedgerMaxEntriesPerLedger` | 50000 | 单 ledger entry 数 | 滚动/offload 粒度 |
| `managedLedgerMinLedgerRolloverTimeMinutes` | 10 | 最小滚动间隔 | 小 ledger 多 |
| `bookkeeperWriteQuorum` | 3 | 写副本数 | 延迟/网络 |
| `bookkeeperAckQuorum` | 2 | 确认副本数 | 可靠性 |
| `retentionTime` | 72h | 保留时间 | 磁盘 |
| `retentionSize` | -1 | 保留大小 | 磁盘 |
| `offloaders` | - | tiered storage | 冷读延迟 |
| `acknowledgmentAtBatchIndexLevelEnabled` | false | 批内 ack | 复杂度 |

### 3.9 语言对照

- **Kafka**：broker 存 partition log；副本复制在 broker 间。
- **RocketMQ**：broker 存 CommitLog + CQ；主从复制。
- **BookKeeper**：独立复制日志库；Pulsar 用它存 ledger。
- **C++**：Pulsar C++ client；broker 是 Java。
- **Rust**：Pulsar Rust client；BookKeeper 仍是 Java。

---

## 4. 关键设计技巧

### 技巧 1：存算分离

- **做法**：broker 不持久化消息，BookKeeper 存 ledger。
- **为什么有效**：broker 按连接/吞吐扩，bookie 按容量/IO 扩；故障域分离。
- **代价**：多一跳网络；组件多；运维复杂。
- **适用边界**：大规模、多租户、需要独立扩缩容；小规模可能过重。

### 技巧 2：ledger + managed ledger

- **做法**：ledger 只追加、关闭不可变；managed ledger 串多个 ledger。
- **为什么有效**：单 ledger 有大小上限；滚动/offload/删除按 ledger；Position 连续。
- **代价**：跨 ledger 读要查元数据；滚动有成本。
- **适用边界**：大 topic/长保留；需要分层存储。

### 技巧 3：ensemble + quorum

- **做法**：写多个 bookie，等 ackQuorum；读任意副本。
- **为什么有效**：单 bookie 故障不影响可用性；延迟比全副本低。
- **代价**：副本多占空间/网络；quorum 配置影响一致性。
- **适用边界**：需要强复制的日志；跨机架/跨区要算延迟。

### 技巧 4：cursor + individual/cumulative ack

- **做法**：每个 subscription 一个 cursor；ack 记录位置/区间；未 ack 可重投。
- **为什么有效**：多订阅独立；至少一次；失败可恢复。
- **代价**：ack 状态占空间；重投可能重复。
- **适用边界**：多订阅消费；业务幂等。

### 技巧 5：tiered storage

- **做法**：关闭 ledger offload 到对象存储，本地删除，读回源。
- **为什么有效**：冷数据成本低；本地 bookie 只留热数据。
- **代价**：冷读延迟；offload 带宽；对象存储一致性。
- **适用边界**：长保留、冷热分明；低延迟冷读要求高时慎用。

### 技巧 6：broker 缓存而不是持久化

- **做法**：broker 缓存热数据/元数据，持久化在 BookKeeper。
- **为什么有效**：broker 无状态，故障/迁移不影响数据。
- **代价**：缓存失效后回源；多一跳。
- **适用边界**：存算分离架构；强一致读要等 LAC。

---

## 5. 反例与边界

| 看起来对的用法 | 实际问题 | 正确做法 |
|---|---|---|
| broker 本地盘当持久化 | broker 挂/迁移丢数据 | 持久化在 BookKeeper |
| 只等一个 bookie 就返回 | 该 bookie 挂就丢 | ackQuorum>=2 |
| 读只读 leader bookie | 单点/热点 | 任意副本回退 |
| ack 后立刻删消息 | 其他订阅还读 | 按 cursor/retention 删 |
| offload 未确认就删本地 | 冷数据丢 | 对象存储成功后再删 |
| 一个 ledger 无限大 | 滚动/offload/恢复难 | maxEntriesPerLedger |
| 忽略 LAC 直接读 | 读到未确认 entry | 只读 LAC 之前 |
| 所有数据都放 bookie | 成本高 | tiered storage |
| 认为 Pulsar 一定比 Kafka 快 | 多一跳/组件多 | 按场景压测 |
| cursor 不持久化 | broker 重启丢进度 | cursor 存 metadata/ledger |

### 压力下会发生什么

- **bookie 慢**：写延迟上升；ackQuorum 可能凑不齐；ensemble change。
- **bookie 挂**：副本回退；读正常，写可能触发替换；容量下降。
- **broker 挂**：无状态，客户端重连；cursor 在元数据，恢复读。
- **offload 慢**：本地 ledger 堆积；需要限流/监控。
- **冷读多**：对象存储延迟高；需要缓存/预取。
- **多订阅**：cursor 多、ack 状态多；retention 受最慢 cursor 影响。
- **跨区复制**：quorum 延迟高；需要机架感知/异步复制。

---

## 6. 最小实现（C++20）

> 目标：把「bookie 复制 + ledger quorum + managed ledger 滚动 + Position + cursor/ack/redelivery + tiered offload」做成能跑、能测、能破坏的小系统。不是 Pulsar broker，但每条不变量都有测试。

### 6.1 文件与结构

```text
day-026-pulsar-bookkeeper/
├── README.md
└── code/
    ├── CMakeLists.txt
    ├── main.cpp                    # 命令行入口
    ├── demo.cpp                    # 滚动/ack/故障/offload 演示
    ├── bench.cpp                   # 5 万发布/读/offload 基准
    ├── src/
    │   ├── common.hpp              # Position / Entry
    │   ├── bookie.hpp/.cpp         # 单 bookie 存储
    │   ├── ledger.hpp/.cpp         # ensemble + quorum
    │   ├── tiered_storage.hpp/.cpp # 对象存储
    │   ├── managed_ledger.hpp/.cpp # 多 ledger 滚动/Position
    │   └── broker.hpp/.cpp         # topic/cursor/receive/ack/offload
    └── tests/
        ├── test_support.hpp/.cpp
        ├── test_registry.cpp       # 14 个用例
        └── tests_pulsar.cpp        # 复制/滚动/cursor/ack/tiered
```

职责边界：`Bookie` 只存；`Ledger` 只管 quorum；`ManagedLedger` 只管多 ledger/Position；`Cursor` 只管订阅进度；`Broker` 编排。所有文件低于 600 行（最大 `tests_pulsar.cpp` 177 行）。

### 6.2 Bookie 复制

```cpp
void Ledger::append(const std::string& payload) {
    int acknowledged = 0;
    for (const auto& bookie : ensemble_) {
        if (bookie->append(id_, static_cast<EntryId>(entries_), payload)) ++acknowledged;
    }
    if (acknowledged < ack_quorum_) {
        throw std::runtime_error("ledger write quorum not met");
    }
    ++entries_;
}
```

### 6.3 ManagedLedger 滚动

```cpp
Position ManagedLedger::append(const std::string& payload, i64 now_ms) {
    if (current_id_ < 0 || local_[current_id_]->entry_count() >= max_entries_per_ledger) {
        local_[current_id_]->close();
        (void)create_ledger();
    }
    auto ledger = local_[current_id_];
    const EntryId entry = static_cast<EntryId>(ledger->entry_count());
    ledger->append(payload);
    return Position{current_id_, entry};
}
```

### 6.4 Position 跨 ledger 读

```cpp
std::vector<Entry> ManagedLedger::read_from(Position start, std::size_t count) const {
    for (LedgerId id : ledger_ids_) {
        if (id < start.ledger) continue;
        const EntryId begin = (id == start.ledger) ? start.entry : 0;
        for (EntryId e = begin; e < entry_count(id) && out.size() < count; ++e) {
            if (const auto entry = read(Position{id, e}); entry) out.push_back(*entry);
        }
    }
    return out;
}
```

### 6.5 cursor/ack

```cpp
std::vector<Entry> Cursor::receive(ManagedLedger& ledger, std::size_t count) {
    auto entries = ledger.read_from(next_, count);
    for (const Entry& entry : entries) pending_.push_back(entry.position);
    next_ = ledger.advance(entries.back().position);
    return entries;
}

bool Cursor::ack(Position position) {
    // 从 pending 删除；已 ack/未知位置返回 false
}
```

### 6.6 tiered offload

```cpp
std::size_t ManagedLedger::offload_closed() {
    for (LedgerId id : ledger_ids_) {
        if (id == current_id_) continue;
        auto it = local_.find(id);
        if (it == local_.end()) continue;
        tiered_.offload(*it->second);
        local_.erase(it);
    }
}
```

### 6.7 运行

```bash
cd step1/week-04-messaging/day-026-pulsar-bookkeeper/code
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

其他入口：

```bash
./build/pulsar_demo --demo
./build/pulsar_demo --bench
./build/pulsar_demo --list
./build/pulsar_demo --case tiered_read
```

### 6.8 预期输出（节选）

```text
== 1. 发布与 managed ledger 滚动 ==
  m0 -> (0,0)
  m1 -> (0,1)
  m2 -> (1,0)
  m3 -> (1,1)
  m4 -> (2,0)
  ledgers=3，local=3

== 2. 订阅、ack、重投 ==
  receive=3，pending=3
  ack 中间一条后 redeliver=2

== 3. bookie 故障，写 quorum 仍成立 ==
  killed bookie0，publish 成功 -> (2,1)

== 4. offload 关闭的 ledger ==
  offloaded=2，local=1，tiered ledgers=2
  从 tiered 读 (0,1)=m1
```

### 6.9 14 个用例

| 组 | 用例 | 验证的不变量 |
|---|---|---|
| Bookie | `bookie` | 追加/读取/连续 entry id |
| Ledger | `ledger_quorum` | 3 副本 ack 2 仍成功 |
| Ledger | `ledger_failure` | 2 个 bookie 挂，写失败 |
| Ledger | `ledger_failover` | 读从其他副本回退 |
| Managed | `managed_roll` | 5 条 / 每 ledger 2 条 -> 3 ledger |
| Position | `position_read` | 跨 ledger 按 Position 读 |
| Cursor | `publish_receive` | 订阅/读取/pending |
| Cursor | `ack` | ack 幂等、pending 减少 |
| Cursor | `redeliver` | 未 ack 重投、顺序保持 |
| Cursor | `independent_cursors` | 多订阅独立进度 |
| Tiered | `tiered_offload` | 关闭 ledger offload、本地删除 |
| Tiered | `tiered_read` | offload 后按 Position 读 |
| Read | `read_from` | 跨 ledger 范围读 |
| Topic | `multi_topic` | 不同 topic 独立 ledger/cursor |

### 6.10 基准（本机实测）

环境：Windows 11 + MinGW-w64 g++ 15.2，Release（`-O2`），单线程。

| 实验 | 结果 |
|---|---|
| 5 万条 publish | 9.0ms；50 个 ledger |
| 前 10000 条 read | 1.6ms |
| offload 49 个 ledger | 5.0ms |
| tiered 读 (0,1) | <1µs（内存模拟） |

数字只说明量级；真实 Pulsar 还要加上网络、BookKeeper 复制、对象存储和跨机架延迟。

### 6.11 三个实现坑

1. **把 broker 当持久化。** 第一版 broker 自己的 vector 存消息，broker 重启就丢；Pulsar 的持久化必须在 BookKeeper，broker 只是缓存/路由。
2. **ack 后立即删消息。** ack 只对当前 subscription 生效；其他订阅还要读，retention 要按 cursor/时间，不是单条 ack 立即删。
3. **offload 没确认就删本地。** 第一版先删本地再 offload，对象存储失败就丢冷数据；必须先 offload 成功，再删本地。

### 6.12 生产化缺口

这个实现刻意省略了：

1. **真实 BookKeeper 协议**：ensemble change、fencing、LAC、恢复；
2. **元数据存储**：ZooKeeper/etcd、ledger 元数据；
3. **多 broker/多 bookie 网络**：单进程模拟；
4. **订阅类型**：exclusive/failover/shared/key_shared；
5. **batch/压缩/加密**：消息格式；
6. **真实 tiered storage**：S3 分片/索引/一致性；
7. **retention/backlog quota**：按 cursor 的保留；
8. **事务/幂等 producer**：Pulsar 事务；
9. **监控**：bookie 延迟、LAC、offload backlog、cursor backlog；
10. **安全/多租户**：认证/授权/配额。

这些缺口不影响本课的核心不变量，但在生产环境里，每一个都可能变成事故。

---

## 7. 如何借鉴到自己的项目

### 7.1 可以复用的模式

- **存算分离**：broker 无状态，存储独立扩。
- **ledger + quorum**：只追加、复制、ack quorum。
- **managed ledger**：多段日志串成逻辑日志。
- **Position**：`(segment, offset)` 跨段定位。
- **cursor/ack/redelivery**：订阅进度与至少一次。
- **tiered storage**：冷数据下沉、读回源。

### 7.2 接口清单

```text
[ ] broker 是否真的无状态？持久化是否在独立存储？
[ ] ledger 滚动大小/时间是否合理？
[ ] writeQuorum/ackQuorum 是否匹配可靠性？
[ ] 读是否能在 bookie 故障时回退？
[ ] Position 是否跨 ledger 连续、可持久化？
[ ] cursor ack 是 individual 还是 cumulative？
[ ] ack 后消息何时删除？retention 是否考虑最慢 cursor？
[ ] offload 成功前是否禁止删本地？
[ ] 冷读延迟/成本是否可接受？
[ ] bookie/broker/offload 是否有监控？
```

### 7.3 迁移步骤

1. **先做 ledger**：只追加、entry id、关闭不可变。
2. **加 quorum**：多 bookie 复制、ack quorum、读回退。
3. **加 managed ledger**：多 ledger 滚动、Position。
4. **加 cursor**：订阅进度、ack、redelivery。
5. **加 tiered storage**：offload、读回源。
6. **加故障注入**：bookie 挂、offload 失败、cursor 落后。

### 7.4 决策表

| 场景 | 建议 | 理由 |
|---|---|---|
| 需要独立扩存储/计算 | Pulsar/存算分离 | broker 无状态 |
| 小规模、低运维 | Kafka/RocketMQ | 组件少 |
| 长保留、冷热分明 | Pulsar + tiered storage | 冷数据下沉 |
| 强复制、多副本 | BookKeeper quorum | ackQuorum |
| 多订阅独立消费 | Pulsar subscription | cursor 独立 |
| 低延迟冷读 | 本地缓存/预取 | 对象存储延迟高 |

---

## 8. 练习

**基础**

1. 把 `max_entries_per_ledger` 改成 1，观察 ledger 数量和 Position。
2. 杀掉一个 bookie，确认 publish 仍成功、read 仍可回退。
3. 杀掉两个 bookie，确认 publish 失败。

**进阶**

1. 实现 cumulative ack：ack 某个 Position 之前全部。
2. 实现 cursor 持久化：broker 重启后恢复 next/pending。
3. 实现 offload 失败注入：对象存储失败时不删本地。
4. 实现 ensemble change：bookie 挂后替换新 bookie。

**挑战**

1. 设计一个 1 亿条/天、保留 7 天、跨 3 机架的 Pulsar 存储方案：bookie 数、quorum、offload、监控。
2. 比较 Pulsar BookKeeper、Kafka ISR、RocketMQ 主从复制的复制/一致性边界。
3. 写一页设计说明：offload 过程中 broker 崩溃，如何保证不丢冷数据？

---

## 9. 自测题

<details>
<summary>点击展开答案</summary>

1. **问题**：Pulsar 的 broker 为什么不存消息？
   **答案**：存算分离：broker 负责协议/路由/缓存，消息持久化在 BookKeeper bookie；broker 可以无状态扩缩容，故障/迁移不丢数据。

2. **问题**：ledger 和 managed ledger 的区别？
   **答案**：ledger 是 BookKeeper 的只追加 entry 序列，关闭后不可变；managed ledger 是 Pulsar topic partition 的逻辑日志，由多个 ledger 串成，对消费者暴露连续 Position。

3. **问题**：writeQuorum 和 ackQuorum 的区别？
   **答案**：writeQuorum 是写副本数（发到几个 bookie）；ackQuorum 是至少几个确认才算成功。3 副本、write=3、ack=2 时，两个 bookie 成功即可返回。

4. **问题**：一个 bookie 挂了，读还能成功吗？
   **答案**：可以，如果其他副本有该 entry；Ledger 读会遍历 ensemble，从任意存活副本回退。若副本数不足/entry 未复制，才失败。

5. **问题**：ack 后消息会立刻删除吗？
   **答案**：不会。ack 只表示当前 subscription 处理到该位置；其他 subscription 还要读，retention 按时间/大小/最慢 cursor 决定删除。

6. **问题**：为什么需要 tiered storage？
   **答案**：长保留的冷数据放 bookie 成本高；关闭 ledger 不可变，适合 offload 到对象存储，本地删除，读时回源，降低存储成本。

7. **问题**：offload 的安全顺序是什么？
   **答案**：先写对象存储并确认成功，再删本地 ledger；否则对象存储失败会丢冷数据。

8. **问题**：Pulsar 和 Kafka 的存储/复制最大区别？
   **答案**：Kafka broker 存 partition log，副本在 broker 间复制；Pulsar broker 无状态，消息存 BookKeeper ledger，复制在 bookie 间。Pulsar 组件更多、多一跳，但存算可独立扩。

</details>

---

## 10. 模式卡片

```text
模式名称：存算分离 + ledger quorum
解决什么问题：存储/计算独立扩缩容，单 bookie 故障不影响可用性。
核心机制：broker 无状态；消息写 BookKeeper ledger 的 ensemble；
          至少 ackQuorum 个 bookie 确认；读任意副本回退。
代价/限制：多一跳网络；组件多；quorum 配置影响延迟/可靠性。
不适用场景：小规模、低运维；强一致低延迟单机。
一个最小例子：3 bookies，kill 1，publish 仍成功；kill 2，publish 失败。
```

```text
模式名称：managed ledger + tiered offload
解决什么问题：topic partition 很大，长保留成本高。
核心机制：多个 ledger 滚动；关闭 ledger offload 到对象存储；本地删除；
          Position 跨 ledger 连续，读自动回源。
代价/限制：跨 ledger 元数据；冷读延迟；offload 带宽/一致性。
不适用场景：低延迟冷读；对象存储不可用。
一个最小例子：5 条 / 每 ledger 2 条 -> 3 ledger；offload 前 2 个，仍能读 (0,1)。
```

---

## 11. 下次预习

- **Day 27 · 可靠投递：至少一次、幂等与 Outbox**。
- 带着三个问题读：
  1. 至少一次、恰好一次分别需要哪些层配合？
  2. 幂等键/去重表/事务 outbox 各补哪一段？
  3. CDC 如何把 DB 变更可靠地变成消息？
- 回看本文的 2.3 和 3.4：Pulsar cursor 的 ack/redelivery 和 Kafka offset、RocketMQ offset 一样，都只是“至少一次”的进度，不是端到端 exactly-once。

---

## 参考资料

- Pulsar 官方文档：[Architecture](https://pulsar.apache.org/docs/concepts-architecture-overview/)、[Managed Ledger](https://pulsar.apache.org/docs/concepts-architecture-overview/#managed-ledgers)、[Tiered Storage](https://pulsar.apache.org/docs/tiered-storage-overview/)（访问日期 2026-12-10）。
- Pulsar 源码：`managed-ledger/.../ManagedLedgerImpl.java`、`ManagedCursorImpl.java`、`OpAddEntry.java`；`pulsar-broker/.../PersistentTopic.java`、`ManagedLedgerOffloader.java`（访问日期 2026-12-10）。
- BookKeeper 文档：[Ledger](https://bookkeeper.apache.org/docs/reference/terminology/)、[Write/ack quorum](https://bookkeeper.apache.org/docs/getting-started/concepts/)（访问日期 2026-12-10）。
- Pulsar 源码：[ManagedLedgerImpl.java](https://github.com/apache/pulsar/blob/master/managed-ledger/src/main/java/org/apache/pulsar/managedledger/impl/ManagedLedgerImpl.java)。
- 本仓库：[W4 primer](../00-primer.md)、[Day 22 Kafka 日志](../day-022-kafka-log/README.md)、[Day 25 RocketMQ](../day-025-rocketmq-commitlog/README.md)。
- 本课代码：[src/](code/src/)、[tests/](code/tests/)、[main.cpp](code/main.cpp)、[CMakeLists.txt](code/CMakeLists.txt)。
