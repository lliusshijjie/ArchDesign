---
day: "24"
title: "Kafka Consumer Group：重平衡与位移"
tool: "Kafka 3.x GroupCoordinator / ConsumerCoordinator / PartitionAssignor"
source:
  - "core/src/main/scala/kafka/coordinator/group/GroupCoordinator.scala：JoinGroup、SyncGroup、Heartbeat、OffsetCommit"
  - "core/src/main/scala/kafka/coordinator/group/GroupMetadata.scala：generation、members、state、assignment"
  - "core/src/main/scala/kafka/coordinator/group/MemberMetadata.scala：member id、session timeout、assignment"
  - "clients/src/main/java/org/apache/kafka/clients/consumer/internals/ConsumerCoordinator.java：join/sync/commit"
  - "clients/src/main/java/org/apache/kafka/clients/consumer/internals/AbstractCoordinator.java：heartbeat、rebalance"
  - "clients/src/main/java/org/apache/kafka/clients/consumer/RangeAssignor.java、CooperativeStickyAssignor.java"
patterns:
  - "消费者组 + generation"
  - "JoinGroup / SyncGroup"
  - "eager vs cooperative rebalance"
  - "session timeout / max.poll.interval"
  - "committed offset 与 __consumer_offsets"
  - "generation fencing"
prerequisites:
  - "Day 22 Kafka 日志：partition、offset、leader/ISR"
  - "Day 23 Kafka Producer：batch、acks、幂等"
  - "W4 primer：至少一次、重复消费"
estimated_minutes: 120
primary_language: "C++20"
secondary_language: "Rust"
---

# Day 24 · Kafka Consumer Group：重平衡与位移

> **一句话结论**：Consumer Group 用 **generation** 把“这一届成员”和“上一届的旧成员”分开；JoinGroup 选 leader、SyncGroup 下发 assignment，重平衡时旧的 assignment 作废，旧 generation 的 offset commit 会被拒绝。消费进度不是“处理到哪”，而是**已提交的 next offset**；在“处理完”和“提交”之间崩溃，就会重复消费。

---

## 0. 本次问题

订单 topic 有 6 个 partition，一个 group 有 3 个消费者：

- 新消费者加入时，6 个 partition 怎么重新分？谁算？
- 旧消费者还没提交 offset，新成员已经开始消费，会不会重复/丢？
- 消费者 A 卡住 2 分钟，为什么被踢出 group？
- `enable.auto.commit=true` 和手动提交，各自在哪个窗口丢/重复？
- `__consumer_offsets` 里到底存了什么？为什么它要 compact？

五个问题对应五组机制：

1. **成员协议**：JoinGroup / SyncGroup / Heartbeat / LeaveGroup；
2. **generation**：每届成员一个编号，旧届的请求被 fencing；
3. **assignment**：leader 用 Range/RoundRobin/CooperativeSticky 算分区；
4. **offset**：`__consumer_offsets` 保存 committed next offset；
5. **失败窗口**：处理与提交之间的崩溃、重平衡、session timeout。

---

## 0.5 先建立直觉

### 一句话直觉

> **Consumer Group 像一组分拣员开早会。**
>
> 组长（leader）把传送带（partition）分给每个人；分完后大家开始干活，每隔一会儿喊一声“我还在”（heartbeat）。有人迟到/卡住，组长重新开会（rebalance），所有人先停手（eager）或只交接变动的那几条带（cooperative）。每个人在进度板上写“我处理到第几件”（commit offset）；写晚了会重复，写早了会漏。

### 生活类比

| Kafka Consumer Group 里的东西 | 生活里的东西 | 为什么像 |
|---|---|---|
| group | 一个分拣班组 | 组内分工，组间各读一份 |
| member | 分拣员 | 一个消费者实例 |
| leader | 组长 | 负责算 assignment |
| coordinator | 调度室 | broker 端管理成员/代际/offset |
| generation | 第几届班组 | 旧届的指令作废 |
| JoinGroup | 报名/开会 | 成员加入，触发 rebalance |
| SyncGroup | 领任务 | leader 下发 assignment |
| heartbeat | 报平安 | 证明自己还活着 |
| session timeout | 多久没报平安算掉线 | 踢人，触发 rebalance |
| max.poll.interval | 两次 poll 之间最长间隔 | 处理太慢，主动离开 |
| partition assignment | 分传送带 | 每个 partition 只给组内一个成员 |
| eager rebalance | 全部停手再重分 | 简单，但停顿大 |
| cooperative rebalance | 只交接变动的传送带 | 停顿小，协议复杂 |
| committed offset | 进度板上的“下一件” | 重启后从这里继续 |
| `__consumer_offsets` | 进度板档案柜 | compacted topic |
| auto.offset.reset | 没有进度时从哪开始 | earliest/latest/none |
| generation fencing | 旧届指令无效 | 防僵尸成员提交 |

### 只需要记住三个词

1. **generation**：每届成员一个编号；rebalance 后旧 generation 的 commit 会被拒绝。
2. **assignment**：一个 partition 在组内只能有一个 owner；leader 算，coordinator 发。
3. **next offset**：committed offset 是“下一条要读的位置”，不是“最后处理的位置”。

### 第一遍可以先跳过

- `GroupCoordinator.scala` 的 `JoinGroup` 状态机、`SyncGroup` 的协议选择；
- cooperative sticky 的迁移算法；
- `__consumer_offsets` 的 compact/分区细节；
- 本文第 6 节的 C++ 实现和基准代码。

第一遍只读：**0.5、1、2、4、5**，能画出「Join → Sync → poll → process → commit → rebalance」的图，并能解释“什么时候重复、什么时候丢”，就够了。

### 先看清“消费进度”到底是什么

```text
partition 0:
  offset 0 1 2 3 4 5 6 7
                  ^
              committed = 5

含义：0..4 已确认处理完；下一次 poll 从 5 开始。
不是：5 已处理完（那要提交 6）。
```

所以：

- 处理完 5 但提交 5 -> 重启后从 5 再读一次（重复）；
- 提交 6 但 5 没处理完 -> 重启后从 6 开始（丢）。

---

## 1. 设计背景：约束从哪里来

### 1.1 为什么需要 group

一个 topic 的 partition 是并行单位：

- 一个 partition 内有序；
- 多个 partition 可以并行消费；
- 一个 partition 在同一 group 内只能给一个 consumer（否则顺序/进度冲突）。

Group 解决：

- 多消费者分工；
- 故障时重新分配；
- 每个 group 独立的 committed offset（不同业务各读一份）。

### 1.2 为什么需要 generation

rebalance 时，成员列表/assignment 会变。如果没有代际：

- 旧成员 A 以为自己还拥有 partition 0，继续处理/提交；
- 新成员 B 已经接手 partition 0；
- A 的旧 offset 提交覆盖 B 的进度，造成重复/丢失。

generation 是 fencing token：

```text
generation 5: A owns p0
rebalance -> generation 6: B owns p0
A commit(generation=5) -> coordinator 拒绝（IllegalGeneration）
B commit(generation=6) -> 接受
```

### 1.3 为什么需要 coordinator

Group 的成员、generation、assignment、offset 需要集中管理：

- 谁在线、谁掉线；
- 当前 generation；
- 当前 assignment；
- committed offset。

Kafka 把这些放在 broker 端的 `GroupCoordinator`，offset 存在内部 topic `__consumer_offsets`。

### 1.4 为什么需要 heartbeat / session timeout

消费者可能：

- 进程崩溃；
- GC 停顿；
- 网络分区；
- 业务处理太慢。

Kafka 用两个不同超时：

- `session.timeout.ms`：heartbeat 线程多久没报平安，coordinator 认为成员掉线；
- `max.poll.interval.ms`：两次 `poll()` 之间最长间隔，超过后 consumer 主动离开 group（处理太慢）。

区别：

- heartbeat 是后台线程，poll 卡住不影响心跳（旧版本）；
- `max.poll.interval` 看的是应用线程有没有继续 poll；
- 两者都会触发 rebalance，但原因不同。

### 1.5 为什么 offset 存在 `__consumer_offsets`

Kafka 不想为每个 group 建外部数据库，于是用自己最擅长的东西：一个 compacted topic。

- key：`group + topic + partition`；
- value：committed offset + metadata；
- compact：每个 key 只保留最新 value；
- 读取：coordinator 从内部 topic 恢复 offset。

好处：复用日志/复制/持久化；坏处：offset 提交也是 Kafka 写，受 coordinator/分区影响。

### 1.6 关键约束

| 约束 | 具体表现 | 对设计的影响 |
|---|---|---|
| 顺序 | 同 partition 内有序 | 一个 partition 只给一个 consumer |
| 并行 | partition 数是并行上限 | consumer 多于 partition 会空闲 |
| 故障 | 成员会崩溃/卡住 | heartbeat + session timeout |
| 重复 | 处理与提交之间崩溃 | 至少一次；业务幂等 |
| 进度 | committed offset | 存在 compacted topic |
| 代际 | rebalance 后旧成员 | generation fencing |
| 停顿 | eager rebalance 全停 | cooperative 减少迁移 |
| 观测 | lag = LEO - committed | 监控积压 |

### 1.7 三个真实失败场景

**失败模式 1：处理完但没提交就崩溃。**

重启后从上次 committed offset 再读，重复处理；如果业务非幂等，重复扣款。

**失败模式 2：自动提交太早。**

`enable.auto.commit=true` 在 poll 返回后按间隔提交，可能“消息还没处理完就提交了”；进程崩溃 -> 丢消息。

**失败模式 3：rebalance 时旧成员还在写。**

旧 generation 的 commit 被拒绝（好事），但旧成员可能已经产生业务副作用；新成员又从旧 offset 重读，造成重复。业务要幂等。

---

## 2. 架构与数据流

### 2.1 组件图

```mermaid
flowchart LR
    C1[Consumer c1] -->|JoinGroup| GC[GroupCoordinator]
    C2[Consumer c2] -->|JoinGroup| GC
    C3[Consumer c3] -->|JoinGroup| GC
    GC --> GM[GroupMetadata<br/>generation / members / state]
    GC --> OS[(OffsetStore<br/>__consumer_offsets)]
    C1 -->|SyncGroup assignment| GC
    GC -->|assignment| C2
    GC -->|assignment| C3
    C1 -->|heartbeat| GC
    C1 -->|OffsetCommit| GC
    GC --> OS
```

### 2.2 Join / Sync 时序

```mermaid
sequenceDiagram
    participant C1 as Consumer c1
    participant C2 as Consumer c2
    participant GC as Coordinator
    C1->>GC: JoinGroup(group, topics)
    GC->>GC: generation++, add member
    GC-->>C1: generation=1, leader=c1, members=[c1]
    C2->>GC: JoinGroup(group, topics)
    GC->>GC: generation++, add member
    GC-->>C1: JoinGroup response (leader sees members)
    GC-->>C2: JoinGroup response
    C1->>C1: 计算 assignment（Range/Cooperative）
    C1->>GC: SyncGroup(generation=2, assignment)
    GC->>GC: 保存 assignment, state=Stable
    GC-->>C1: assignment
    C2->>GC: SyncGroup(generation=2)
    GC-->>C2: assignment
```

### 2.3 消费与提交

```mermaid
sequenceDiagram
    participant C as Consumer
    participant B as Broker
    participant OS as __consumer_offsets
    C->>B: Fetch(offset=5)
    B-->>C: records 5..9
    C->>C: 处理 5..9
    C->>B: OffsetCommit(generation, offset=10)
    B->>OS: append(group,partition -> 10)
    Note over C: 如果这里崩溃，重启从 5 重读
```

### 2.4 状态机

```mermaid
stateDiagram-v2
    [*] --> Empty
    Empty --> PreparingRebalance: JoinGroup
    PreparingRebalance --> Stable: SyncGroup
    Stable --> PreparingRebalance: join/leave/timeout
    PreparingRebalance --> Empty: all members gone
    Stable --> Dead: group deleted
```

### 2.5 关键对象

| 对象 | 职责 | 生命周期 |
|---|---|---|
| `GroupCoordinator` | 成员、generation、Join/Sync、commit 校验 | broker 生命周期 |
| `GroupMetadata` | 当前 group 状态/成员/assignment | group 生命周期 |
| `MemberMetadata` | member id、topics、session timeout、assignment | 成员生命周期 |
| `PartitionAssignor` | leader 计算 assignment | 一次 rebalance |
| `OffsetStore` | `(group,partition)->offset` | 持久 |
| `ConsumerCoordinator` | 客户端 join/sync/commit/heartbeat | consumer 生命周期 |
| `generation` | fencing token | 每届 rebalance |
| `committed offset` | 下一条要读的位置 | 持久 |

### 2.6 五条不变量

1. **一个 partition 在同一 group 内最多一个 owner。**
2. **assignment 只在 Stable generation 有效。**
3. **旧 generation 的 commit 必须被拒绝。**
4. **committed offset 是 next offset，不是 last processed。**
5. **rebalance 期间旧 owner 的副作用仍可能已发生。** 业务幂等。

---

## 3. 源码关键路径（Kafka 3.x）

### 3.1 `GroupCoordinator.handleJoinGroup`

`JoinGroup` 的职责：

1. 找到/创建 group；
2. 校验 member id（空则生成）；
3. 更新 member metadata（topics、session timeout、rebalance timeout）；
4. `generation++`；
5. 选 leader（通常是第一个成员）；
6. 返回 JoinGroup response：generation、leader、members、protocol。

简化：

```scala
def handleJoinGroup(groupId, memberId, ...): JoinGroupResult = {
  group.currentState match {
    case Empty | Stable | PreparingRebalance =>
      val member = group.getOrCreateMember(memberId, ...)
      group.prepareRebalance()
      // leader 收集所有成员的 metadata
      ...
  }
}
```

### 3.2 `GroupCoordinator.handleSyncGroup`

`SyncGroup` 的职责：

1. 校验 generation / member；
2. leader 提交 assignment；
3. coordinator 保存 assignment，状态置 Stable；
4. follower 从保存的 assignment 取自己的部分。

简化：

```scala
def handleSyncGroup(groupId, generation, memberId, assignment): SyncGroupResult = {
  val group = groupManager.getGroup(groupId)
  if (generation != group.generationId) throw new IllegalGenerationException
  if (memberId == group.leaderId) {
    group.setAssignment(assignment)
  }
  group.currentState = Stable
  group.getAssignment(memberId)
}
```

### 3.3 `GroupMetadata`

`GroupMetadata` 保存：

- `generationId`；
- `leaderId`；
- `members: Map[String, MemberMetadata]`；
- `state: Empty/PreparingRebalance/CompletingRebalance/Stable/Dead`；
- `assignment: Map[String, Array[Byte]]`。

每次 rebalance：

- `generationId += 1`；
- 清空/重算 assignment；
- 旧成员需要重新 Join/Sync。

### 3.4 `ConsumerCoordinator` 与 `AbstractCoordinator`

客户端侧：

- `ensureActiveGroup`：JoinGroup + SyncGroup；
- `heartbeat` 线程定期发 Heartbeat；
- `poll` 时检查 rebalance、更新 fetch positions；
- `commitOffsetsSync/Async` 发 OffsetCommit；
- `maybeAutoCommitOffsetsAsync` 按 `auto.commit.interval.ms` 提交。

### 3.5 `PartitionAssignor`

Kafka 提供：

- `RangeAssignor`：按 topic 的 partition 范围分；
- `RoundRobinAssignor`：轮询；
- `StickyAssignor`：尽量保留旧 assignment；
- `CooperativeStickyAssignor`：增量 revoke，配合 cooperative 协议。

leader 拿到所有成员的 metadata（订阅的 topic），计算 `Map[member, List[partition]]`。

### 3.6 `OffsetCommit` 与 `__consumer_offsets`

`OffsetCommitRequest` 带：

- group id；
- generation；
- member id；
- `(topic, partition) -> offset`。

coordinator 校验 generation/member 后，把 offset 写入内部 topic。key 是 `(group, topic, partition)`，value 是 offset/metadata；compaction 保留最新。

### 3.7 generation fencing

`handleOffsetCommit`：

```scala
if (generation != group.generationId) {
  throw new IllegalGenerationException
}
if (!group.hasMember(memberId)) {
  throw new UnknownMemberIdException
}
```

旧成员重试 commit 时会被拒绝；它应该重新 JoinGroup，拿到新 generation。

### 3.8 `max.poll.interval` 与 session timeout

- `session.timeout.ms`：coordinator 多久没收到 heartbeat 就踢人；
- `max.poll.interval.ms`：consumer 两次 poll 间隔超过后，主动发 LeaveGroup（或停止 heartbeat），触发 rebalance；
- `heartbeat.interval.ms`：heartbeat 频率，通常 `session.timeout/3`。

### 3.9 配置地图

| 配置 | 默认 | 作用 | 调大的代价 |
|---|---|---|---|
| `session.timeout.ms` | 45s | 心跳超时 | 故障发现慢 |
| `heartbeat.interval.ms` | 3s | 心跳间隔 | 网络流量 |
| `max.poll.interval.ms` | 5min | 处理太慢踢人 | 故障发现慢 |
| `max.poll.records` | 500 | 单次 poll 记录数 | 单批处理时间 |
| `enable.auto.commit` | true | 自动提交 | 重复/丢失窗口 |
| `auto.commit.interval.ms` | 5s | 自动提交间隔 | 重复窗口 |
| `auto.offset.reset` | latest | 无 offset 时从哪读 | 首次消费行为 |
| `partition.assignment.strategy` | Range/CooperativeSticky | 分配策略 | 迁移量/停顿 |
| `group.instance.id` | null | 静态成员 | 重启不立即 rebalance |

### 3.10 语言对照

- **RocketMQ**：消费组 + MessageQueue 分配，重平衡由客户端/ broker 协调；offset 存 broker。
- **Pulsar**：subscription + consumer，有 ack/negative ack；key_shared 订阅支持按 key 分配。
- **RabbitMQ**：consumer 竞争同一队列；没有 partition assignment，但有 unacked/requeue。
- **C++ librdkafka**：`rd_kafka_consumer_poll` + `rd_kafka_commit`，rebalance 回调 `rebalance_cb`。
- **Rust rdkafka**：类似，`Consumer::commit` / `subscribe`。

---

## 4. 关键设计技巧

### 技巧 1：用 generation 做 fencing

- **做法**：每次 rebalance `generation++`；commit/sync 带 generation；旧代拒绝。
- **为什么有效**：旧成员无法覆盖新成员的进度；分布式系统中用单调 token 隔离“上一届”。
- **代价**：旧成员需要重新 Join；提交失败要处理。
- **适用边界**：所有“成员会变”的组协议。

### 技巧 2：leader 算 assignment，coordinator 只下发

- **做法**：JoinGroup 时 leader 拿到所有成员 metadata，客户端用 assignor 计算；SyncGroup 交给 coordinator。
- **为什么有效**：coordinator 不需要理解业务分区策略；策略可插拔。
- **代价**：leader 是单点计算；成员多时 JoinGroup response 大。
- **适用边界**：Kafka 式 group；小规模也可 coordinator 算（本课简化）。

### 技巧 3：eager vs cooperative

- **做法**：eager 全撤销再分配；cooperative 只撤销迁移的 partition。
- **为什么有效**：cooperative 减少“全组停手”的时间和重复处理。
- **代价**：协议更复杂；需要 assignor 支持增量 revoke。
- **适用边界**：大规模 group、低停顿；简单场景 eager 足够。

### 技巧 4：heartbeat 与 max.poll 分工

- **做法**：heartbeat 线程证明存活；max.poll 看应用线程是否继续消费。
- **为什么有效**：区分“进程死了”和“处理卡住”；后者 heartbeat 仍然正常。
- **代价**：两个超时要一起调；调大故障发现慢。
- **适用边界**：所有 consumer group；处理时间波动大的业务要调 max.poll。

### 技巧 5：commit next offset

- **做法**：处理完一批后提交 `last_offset + 1`。
- **为什么有效**：重启后从下一条开始；语义清晰。
- **代价**：处理与提交之间崩溃会重复；提交太早会丢。
- **适用边界**：至少一次；exactly-once 要事务/幂等。

### 技巧 6：compacted `__consumer_offsets`

- **做法**：offset 作为 compacted topic 的 key/value；每个 key 保留最新。
- **为什么有效**：复用日志复制/持久化；恢复时只读最新。
- **代价**：offset 提交也是 Kafka 写；coordinator 负载/分区影响。
- **适用边界**：Kafka 内部 offset 存储；外部系统可用 Redis/DB。

---

## 5. 反例与边界

| 看起来对的用法 | 实际问题 | 正确做法 |
|---|---|---|
| consumer 数 > partition 数 | 多余 consumer 空闲 | 控制 consumer 数或增 partition |
| 自动提交 + 异步处理 | 消息没处理完就提交 -> 丢 | 处理完手动提交 |
| 处理完不提交 | 重启重复 | 至少一次 + 幂等 |
| 提交 last processed | 重启重复最后一条 | 提交 next offset |
| 旧成员继续 commit | 覆盖新成员进度 | generation fencing；旧成员重新 join |
| session timeout 很大 | 故障发现慢 | 按 p99 心跳/网络调 |
| max.poll 很小 | 正常处理被踢 | 大于 p99 处理时间 |
| eager rebalance 频繁 | 全组停顿 | cooperative/static membership |
| 认为 rebalance 不丢消息 | 旧成员副作用已发生 | 业务幂等/去重 |
| offset 存外部 DB 就安全 | 双写一致性 | Outbox/事务/幂等 |

### 压力下会发生什么

- **成员频繁重启**：rebalance 风暴；cooperative/static membership 减少。
- **处理太慢**：max.poll 超时，成员被踢；rebalance，重复处理。
- **网络分区**：heartbeat 丢失，session timeout；旧成员可能还在跑（脑裂），generation fencing 阻止提交。
- **大量 partition**：JoinGroup response/assignment 大；leader 计算/传输成本高。
- **consumer 落后**：lag 增长；retention 可能在追上之前删数据（`OffsetOutOfRange`）。
- **offset 提交失败**：重复消费；重试/幂等。
- **rebalance 期间**：消费暂停；eager 全停，cooperative 部分停。

---

## 6. 最小实现（C++20）

> 目标：把「成员 + generation + Join/Sync + range/cooperative 分配 + offset commit/fetch + session timeout + generation fencing」做成能跑、能测、能破坏的小系统。不是 Kafka consumer，但每条不变量都有测试。

### 6.1 文件与结构

```text
day-024-consumer-group/
├── README.md
└── code/
    ├── CMakeLists.txt
    ├── main.cpp                    # 命令行入口
    ├── demo.cpp                    # Join/Sync/commit/rebalance/timeout 演示
    ├── bench.cpp                   # 100k partition 分配/20k offset 基准
    ├── src/
    │   ├── common.hpp              # Partition / Offset / Generation
    │   ├── assignment.hpp/.cpp     # range / round-robin / cooperative
    │   ├── offset_store.hpp/.cpp   # __consumer_offsets 模拟
    │   └── group_coordinator.hpp/.cpp # 成员、generation、Join/Sync、commit
    └── tests/
        ├── test_support.hpp/.cpp
        ├── test_registry.cpp       # 14 个用例
        └── tests_group.cpp         # 分配/join/sync/rebalance/offset/timeout
```

职责边界：`assignment` 只算映射；`OffsetStore` 只存 offset；`GroupCoordinator` 只管成员/代际/协议。所有文件低于 600 行（最大 `tests_group.cpp` 190 行）。

### 6.2 range 分配

```cpp
Assignment assign_range(const MemberList& members, const PartitionList& partitions) {
    const MemberList ms = sorted_members(members);
    const PartitionList ps = sorted_partitions(partitions);
    Assignment out;
    for (const auto& member : ms) out[member] = {};

    const std::size_t base = ps.size() / ms.size();
    const std::size_t extra = ps.size() % ms.size();
    std::size_t index = 0;
    for (std::size_t i = 0; i < ms.size(); ++i) {
        const std::size_t count = base + (i < extra ? 1 : 0);
        for (std::size_t j = 0; j < count; ++j) out[ms[i]].push_back(ps[index++]);
    }
    return out;
}
```

### 6.3 cooperative：保留旧 owner

```cpp
CooperativePlan assign_cooperative(const Assignment& previous, const MemberList& members,
                                   const PartitionList& partitions) {
    // 1. 保留仍然有效的旧 assignment
    // 2. 被移除的成员/分区进入 revoked
    // 3. 未分配的 partition 给当前负载最小的成员
}
```

### 6.4 Join / Sync

```cpp
JoinResult GroupCoordinator::join(const std::string& member_id, ...) {
    auto [it, inserted] = members_.try_emplace(member_id, Member{topics, now_ms});
    if (was_empty) leader_ = member_id;
    ++generation_;
    assignments_.clear();
    state_ = GroupState::PreparingRebalance;
    return {generation_, member_id, leader_, members()};
}

SyncResult GroupCoordinator::sync(const std::string& member_id, Generation generation,
                                  const std::optional<Assignment>& leader_assignment, ...) {
    if (members_.find(member_id) == members_.end()) throw UnknownMember();
    if (generation != generation_) throw IllegalGeneration();
    if (leader_assignment) {
        if (member_id != leader_) throw NotLeader();
        assignments_ = *leader_assignment;
        state_ = GroupState::Stable;
    }
    return {generation_, assignments_[member_id]};
}
```

### 6.5 generation fencing

```cpp
void GroupCoordinator::commit(const std::string& member_id, Generation generation,
                              const std::map<Partition, Offset>& offsets, i64 now_ms) {
    if (members_.find(member_id) == members_.end()) throw UnknownMember();
    if (generation != generation_) throw IllegalGeneration();
    offsets_.commit(group_, member_id, generation, offsets);
}
```

### 6.6 offset store

```cpp
std::optional<Offset> OffsetStore::fetch_or_reset(const std::string& group, Partition partition,
                                                  ResetPolicy policy) const {
    if (const auto committed = fetch(group, partition); committed) return committed;
    if (policy == ResetPolicy::None) return std::nullopt;
    if (policy == ResetPolicy::Earliest) return 0;
    auto it = log_end_.find(partition);
    return it == log_end_.end() ? 0 : it->second;
}
```

### 6.7 运行

```bash
cd step1/week-04-messaging/day-024-consumer-group/code
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

其他入口：

```bash
./build/group_demo --demo
./build/group_demo --bench
./build/group_demo --list
./build/group_demo --case generation_fence
```

### 6.8 预期输出（节选）

```text
== 1. range 分配 ==
  c1: 0 1 2 3
  c2: 4 5 6
  c3: 7 8 9

== 2. Join / Sync ==
  generation=2 leader=c1 members=2
  c2 assignment: 3 4 5

== 3. commit / generation fencing ==
  committed offset(0)=100
  old generation commit rejected: illegal generation

== 4. cooperative：只撤销迁移的分区 ==
  revoked keys=0（c1/c2 保留原分区）

== 5. heartbeat / session timeout ==
  expired members=1，remaining=2
```

### 6.9 14 个用例

| 组 | 用例 | 验证的不变量 |
|---|---|---|
| 分配 | `range_assignment` | range 覆盖全部、无重复 |
| 分配 | `round_robin` | 轮询分配 |
| 分配 | `cooperative` | 保留旧 owner，只补新分区 |
| 分配 | `cooperative_revoked` | 移除成员的 partition 被 revoke |
| 协议 | `join` | generation 递增、leader 选择 |
| 协议 | `sync` | leader 下发、follower 领取 |
| 重平衡 | `rebalance_add` | 新成员触发、旧 assignment 清空 |
| 重平衡 | `leave` | 成员离开、leader 重新选 |
| offset | `commit_fetch` | 提交/读取 next offset |
| fencing | `generation_fence` | 旧 generation 提交被拒 |
| 协议 | `unknown_member` | 未知成员 sync/commit 被拒 |
| offset | `reset_policy` | earliest/latest/none |
| 超时 | `heartbeat_expire` | session timeout 踢人、generation 递增 |
| 分配 | `validate` | 缺分区/重复/未知成员被拒 |

### 6.10 基准（本机实测）

环境：Windows 11 + MinGW-w64 g++ 15.2，Release（`-O2`），单线程。

| 实验 | 结果 |
|---|---|
| 10 万 partition / 200 成员 range | 3.4ms；validate=true |
| 同规模 cooperative 重分配 | 31.3ms |
| 20k offset commit | 2.8ms |
| 20k offset fetch | 1.2ms |

数字只说明量级；真实 Kafka 还要加上网络、序列化、coordinator 分区和 rebalance 协议开销。

### 6.11 三个实现坑

1. **把 committed offset 当成 last processed。** 第一版提交最后处理的位置，重启后重复最后一条；正确是提交 `last_offset + 1`。
2. **rebalance 后没清旧 assignment。** 新成员加入后，旧成员仍按旧 assignment 消费，导致一个 partition 两个 owner；Join 时必须清空 assignment。
3. **cooperative 把旧 owner 全撤销。** 第一版直接重新 range 分配，所有 partition 都换 owner，等于 eager；cooperative 要先保留仍有效的旧 assignment，只迁移新增/失效的部分。

### 6.12 生产化缺口

这个实现刻意省略了：

1. **网络协议**：JoinGroup/SyncGroup/Heartbeat 的真实请求/响应；
2. **多 topic**：只模拟单 topic 的 partition；
3. **多 coordinator/broker**：单进程 group；
4. **rebalance 协议**：没有 `CompletingRebalance`、protocol 选择、成员 metadata 编码；
5. **真实 assignor**：没有 sticky 的完整优化目标；
6. **offset 持久化**：内存 map，没有 `__consumer_offsets` 日志/compact；
7. **自动提交**：没有 `enable.auto.commit`/间隔；
8. **消费者 fetch**：没有 poll/fetch/位置管理；
9. **静态成员**：没有 `group.instance.id`；
10. **监控**：没有 lag、rebalance 次数、commit 延迟、心跳失败。

这些缺口不影响本课的核心不变量，但在生产环境里，每一个都可能变成事故。

---

## 7. 如何借鉴到自己的项目

### 7.1 可以复用的模式

- **成员协议**：Join/Sync/Heartbeat/Leave。
- **generation fencing**：单调代际隔离旧成员。
- **leader 算分配**：策略可插拔。
- **cooperative 增量迁移**：只撤销变动的分区。
- **next offset 语义**：提交“下一条”。
- **compacted 进度存储**：key 保留最新。
- **session timeout + max.poll 分工**：区分死掉/卡住。

### 7.2 接口清单

```text
[ ] 一个 partition 是否只有一个 owner？
[ ] 每次 rebalance 是否 generation++？旧代 commit 是否拒绝？
[ ] commit 的是 next offset 还是 last processed？
[ ] 处理与提交之间崩溃，业务是否幂等？
[ ] auto.commit 是否关闭？提交时机是否在业务成功之后？
[ ] session.timeout / max.poll.interval 是否匹配处理时间？
[ ] rebalance 是 eager 还是 cooperative？停顿是否可接受？
[ ] consumer 数是否 <= partition 数？
[ ] lag/rebalance/commit 失败是否有监控？
[ ] 是否有静态成员/优雅下线，避免重启风暴？
```

### 7.3 迁移步骤

1. **先做单 consumer + 手动 commit**：确认 next offset 语义。
2. **加 group/generation**：Join/Sync/Heartbeat，旧代 fencing。
3. **加 assignment**：先 range，再 cooperative。
4. **加 offset store**：先内存/DB，再 compacted topic。
5. **加故障注入**：成员崩溃、超时、rebalance、旧代 commit。
6. **加幂等**：业务唯一键/去重表。
7. **加监控**：lag、rebalance、commit 延迟。

### 7.4 决策表

| 场景 | 建议 | 理由 |
|---|---|---|
| 顺序消费 | partition 内单 owner | 跨 partition 无全局顺序 |
| 低停顿 | cooperative + static membership | 减少全组 revoke |
| 不能丢 | 处理完再 commit + 幂等 | 至少一次 |
| 不能重复 | 事务/幂等消费 | commit 窗口无法消除 |
| consumer 多 | 增 partition 或减 consumer | 并行上限是 partition 数 |
| 处理慢 | 调大 max.poll.interval / 减 max.poll.records | 防被踢 |
| 进程频繁重启 | group.instance.id | 静态成员减少 rebalance |

---

## 8. 练习

**基础**

1. 把 10 个 partition 分给 4 个成员，观察 range 的余数分配。
2. 把 `session_timeout` 改成 5s，观察 heartbeat 后 expire 的行为。
3. 用旧 generation 提交 offset，确认被拒绝。

**进阶**

1. 实现 `StickyAssignor` 的最小版本：在 cooperative 基础上平衡负载。
2. 实现 `max.poll.interval`：poll 间隔超时后主动 leave。
3. 实现自动提交：`enable.auto.commit` + 间隔，比较重复/丢失窗口。
4. 实现多 topic 的 assignment。

**挑战**

1. 设计一个 100 个 consumer、1000 个 partition 的 rebalance 方案：eager/cooperative、session timeout、static membership、监控。
2. 比较 Kafka consumer group、RocketMQ 消费组、Pulsar subscription 的重平衡/offset 语义。
3. 写一页设计说明：rebalance 期间旧成员已经产生副作用，如何保证业务只生效一次？

---

## 9. 自测题

<details>
<summary>点击展开答案</summary>

1. **问题**：generation 的作用是什么？
   **答案**：给每一届成员一个单调编号；rebalance 后 generation++，旧 generation 的 commit/sync 被拒绝，防止旧成员覆盖新成员的进度/assignment。

2. **问题**：JoinGroup 和 SyncGroup 分别做什么？
   **答案**：JoinGroup 让成员加入、触发 rebalance、选 leader、收集成员 metadata；SyncGroup 由 leader 提交 assignment，coordinator 保存并下发给 follower。

3. **问题**：eager 和 cooperative rebalance 的区别？
   **答案**：eager 让所有成员先撤销全部 partition，再重新分配，停顿大；cooperative 只撤销需要迁移的 partition，其他继续消费，停顿小但协议复杂。

4. **问题**：committed offset 是什么含义？
   **答案**：下一条要读的位置（next offset）。处理完 offset 5 后应提交 6；提交 5 会导致重启后重复 5。

5. **问题**：session timeout 和 max.poll.interval 的区别？
   **答案**：session timeout 看 heartbeat 线程是否还活着；max.poll.interval 看应用线程两次 poll 的间隔（处理是否卡住）。两者都会触发 rebalance。

6. **问题**：自动提交有什么风险？
   **答案**：可能在消息还没处理完时提交（丢），也可能在处理完后没来得及提交（重复）；可靠业务通常关闭自动提交，处理成功后手动提交。

7. **问题**：rebalance 时旧成员已经产生业务副作用怎么办？
   **答案**：generation fencing 只能阻止旧成员继续提交，不能回滚已发生的副作用；业务必须用幂等键/去重表/事务，保证重复处理只生效一次。

8. **问题**：为什么 consumer 数超过 partition 数没有意义？
   **答案**：一个 partition 在组内只能给一个 consumer；多出来的 consumer 分不到 partition，只会增加 rebalance/心跳开销。

</details>

---

## 10. 模式卡片

```text
模式名称：generation fencing 的消费者组
解决什么问题：成员变化时，旧成员不能覆盖新成员的 assignment/offset。
核心机制：每次 rebalance generation++；Join/Sync/Commit 带 generation；
          coordinator 校验；旧代返回 IllegalGeneration。
代价/限制：旧成员要重新 join；commit 失败要处理；不能回滚已发生的副作用。
不适用场景：无成员变化的单消费者；不需要进度隔离的场景。
一个最小例子：gen5 的 c1 提交 offset -> rebalance 到 gen6 -> c1 提交被拒。
```

```text
模式名称：cooperative 增量重平衡
解决什么问题：eager rebalance 全组停手，迁移成本高。
核心机制：保留仍有效的旧 assignment；只 revoke 需要迁移的 partition；
          新 owner 接管后再恢复消费。
代价/限制：协议复杂；需要 assignor 支持；迁移期间仍有短暂重复。
不适用场景：小规模/可接受停顿；assignor 不支持增量 revoke。
一个最小例子：c1{0,1,2} c2{3,4,5} 加 c3 -> 只把 4/5 迁给 c3，0-3 不动。
```

---

## 11. 下次预习

- **Day 25 · RocketMQ：CommitLog + ConsumeQueue**。
- 带着三个问题读：
  1. 为什么 RocketMQ 把所有队列写进一个 CommitLog，而不是每个队列一个文件？
  2. ConsumeQueue 存什么？为什么它是“轻量索引”？
  3. 事务消息的半消息/回查如何避免“本地事务成功、消息没发出去”？
- 回看本文的 2.3 和 3.6：Kafka 用 partition log + `__consumer_offsets`，RocketMQ 用 CommitLog + ConsumeQueue + broker 端 offset，两者的“日志/索引/进度”分层可以对照。

---

## 参考资料

- Kafka 官方文档：[Consumer Configs](https://kafka.apache.org/documentation/#consumerconfigs)、[Consumer Group Protocol](https://kafka.apache.org/documentation/#impl_consumerrebalance)、[Design](https://kafka.apache.org/documentation/#design)（访问日期 2026-12-06）。
- Kafka 源码：`core/src/main/scala/kafka/coordinator/group/GroupCoordinator.scala`、`GroupMetadata.scala`、`MemberMetadata.scala`；`clients/src/main/java/org/apache/kafka/clients/consumer/internals/ConsumerCoordinator.java`、`AbstractCoordinator.java`（访问日期 2026-12-06）。
- Kafka 源码：[GroupCoordinator.scala](https://github.com/apache/kafka/blob/trunk/core/src/main/scala/kafka/coordinator/group/GroupCoordinator.scala)、[ConsumerCoordinator.java](https://github.com/apache/kafka/blob/trunk/clients/src/main/java/org/apache/kafka/clients/consumer/internals/ConsumerCoordinator.java)。
- Kafka KIP-429：Incremental Cooperative Rebalancing（cooperative 协议）。
- 本仓库：[W4 primer](../00-primer.md)、[Day 22 Kafka 日志](../day-022-kafka-log/README.md)、[Day 23 Kafka Producer](../day-023-kafka-producer/README.md)。
- 本课代码：[src/](code/src/)、[tests/](code/tests/)、[main.cpp](code/main.cpp)、[CMakeLists.txt](code/CMakeLists.txt)。
