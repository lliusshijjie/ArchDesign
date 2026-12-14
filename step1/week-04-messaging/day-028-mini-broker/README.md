---
day: "28"
title: "周复盘：Mini Broker"
tool: "W4 消息队列复盘"
source:
  - "本课 code/src/segment.cpp：append-only segment + 稀疏索引"
  - "本课 code/src/partition_log.cpp：多 segment 滚动、retention、truncate"
  - "本课 code/src/broker.cpp：partition、consumer group、fetch/ack/redeliver"
  - "Day 22–27：Kafka 日志、Producer、Consumer Group、RocketMQ、Pulsar、可靠投递"
patterns:
  - "append-only segment + offset"
  - "稀疏索引"
  - "read offset vs committed offset"
  - "at-least-once + redelivery"
  - "retention + out-of-range"
  - "日志为事实来源、索引可重建"
prerequisites:
  - "Day 22–27"
  - "W4 primer"
estimated_minutes: 120
primary_language: "C++20"
secondary_language: "Rust"
---

# Day 28 · 周复盘：Mini Broker

> **一句话结论**：把本周的零件装成一台小机器：**append-only 日志（segment + offset + 索引）+ 分区 + consumer group 的 read/committed offset + ack/redelivery + retention**。它不追求 Kafka 的全部功能，而是把「顺序、进度、重复、淘汰」这四条不变量跑通、测坏、再修好。

---

## 0. 本周回顾

| Day | 主题 | 一句话 | 在 Mini Broker 里的位置 |
|---|---|---|---|
| 22 | Kafka 日志 | 分段 + 稀疏索引 + page cache/zero-copy | `Segment` / `PartitionLog` |
| 23 | Kafka Producer | 攒批、重试、PID/sequence 幂等 | 未集成（扩展） |
| 24 | Consumer Group | Join/Sync、generation、offset | group + read/committed（简化） |
| 25 | RocketMQ | CommitLog + ConsumeQueue | `PartitionLog` 的另一种组织方式 |
| 26 | Pulsar | BookKeeper ledger + managed ledger + cursor | 多 ledger + Position 的思想 |
| 27 | 可靠投递 | Outbox + inbox + 至少一次 | ack/redelivery 的边界 |
| 28 | 周复盘 | 把日志、offset、consumer、ack 装起来 | 本课 |

今天的目标：

```text
produce(key, value)
  -> 选择 partition
  -> append 到 PartitionLog
  -> 返回 offset

fetch(group, partition, n)
  -> 从 group.read 读
  -> 推进 read（但还没提交）
  -> 返回消息

ack(group, partition, offset)
  -> 推进 committed
  -> 未 ack 的 [committed, read) 可以 redeliver
```

---

## 0.5 先建立直觉

### 一句话直觉

> **Mini Broker 像一个有多个收件格的邮局。**
>
> 每个收件格（partition）是一本按行号追加的账本；寄件（produce）只在格子里往后写。取件人（consumer group）有一张取件卡：`read` 是“我拿到第几行”，`committed` 是“我确认到第几行”。拿走的件还没盖章（ack），就会留在“待确认”里，重新派送；格子满了/旧了，整段账本搬走（retention），旧卡号就会「out of range」。

### 生活类比

| Mini Broker 里的东西 | 生活里的东西 | 为什么像 |
|---|---|---|
| topic | 一类邮件 | 逻辑分类 |
| partition | 收件格 | 每格独立 offset |
| segment | 一本账 | 写满换下一本 |
| offset | 行号 | 格内单调 |
| index | 目录页 | 稀疏定位 |
| produce | 寄件 | 追加 |
| fetch | 取件 | 从 read 往后拿 |
| read offset | 拿到第几行 | 当前消费位置 |
| committed offset | 盖章到第几行 | 已确认进度 |
| ack | 盖章 | 推进 committed |
| redelivery | 未盖章重送 | [committed, read) |
| group | 一类取件人 | 各自独立进度 |
| retention | 旧账本下架 | 整段删除 |
| out-of-range | 卡号太旧 | 已删数据读不到 |

### 只需要记住三个词

1. **日志**：append-only + segment + offset；事实来源。
2. **进度**：read（拿到哪）和 committed（确认到哪）是两件事。
3. **至少一次**：没 ack 的会重投；业务要幂等。

### 第一遍可以先跳过

- 稀疏索引 + 位置数组的实现；
- `truncate` 的段重建；
- 多 group map 的 key 设计；
- 本文第 6 节的完整代码和基准。

第一遍只读：**0.5、1、2、4、5**，能画出 produce/fetch/ack/redeliver/retention 的图，并能解释“为什么 read 和 committed 分开”，就够了。

---

## 1. 设计背景：要装哪些零件

### 1.1 为什么是 append-only segment

- 顺序写；
- 只追加 active segment；
- 段满滚动；
- 删除整段；
- 索引可重建。

Day 22 已经验证：一个 partition 由多个 segment 组成，段内按 offset 有序，稀疏索引定位。

### 1.2 为什么 partition

- 一个 topic 可以有多个 partition；
- 每个 partition 内有序，跨 partition 无序；
- 消费者组按 partition 分配并行；
- 吞吐/并行上限是 partition 数。

Mini Broker 用 key hash 选 partition：同 key 稳定落到同一分区。

### 1.3 为什么 read 和 committed 分开

如果只有一个 offset：

- fetch 后立刻把它当“已消费” -> 进程崩溃会丢；
- fetch 后不推进 -> 同一 consumer 会一直读同一条。

所以拆成：

```text
read:      下一次 fetch 从哪读（消费位置）
committed: 已确认到哪（ack 位置）
pending = read - committed
```

崩溃后，已 ack 的不重投，未 ack 的从 committed 重投（至少一次）。

### 1.4 为什么 ack 是累积的

本课 `ack(offset)` 把 committed 推进到 `offset+1`，隐含「ack 某条代表它之前的都确认」/或只按顺序 ack。真实 Kafka/RocketMQ 有逐条/累积/批量 ack 的不同语义；Mini Broker 选累积，简化实现。

代价：

- 乱序 ack 可能把未处理的前一条也标记为已确认（如果业务允许累积）；
- 需要按分区顺序处理，或使用更细的 ack 结构。

### 1.5 为什么 retention 会 out-of-range

日志不能无限保留：

- 按大小/时间删最老 segment；
- `earliest_offset` 前移；
- 消费者 committed/read 小于 earliest -> 数据已经不在，抛 `OffsetOutOfRange`；
- 业务要决定：跳过、重置到 earliest、告警。

### 1.6 关键约束

| 约束 | 具体表现 | 对设计的影响 |
|---|---|---|
| 顺序 | partition 内 offset 递增 | 单写者/顺序追加 |
| 并行 | partition 数 | 消费并行上限 |
| 重复 | 未 ack 重投 | 幂等 |
| 丢 | retention 删数据 | out-of-range/告警 |
| 进度 | read/committed | 两个 offset |
| 存储 | segment 滚动 | retention 整段删 |
| 恢复 | 索引可重建 | 日志为事实来源 |
| 多组 | 每组独立进度 | group cursor map |

### 1.7 三个失败模式

**失败模式 1：fetch 就把 committed 推进。**

消费者崩溃会丢消息；Mini Broker 用 read/committed 分离避免。

**失败模式 2：retention 删掉未消费数据。**

没有 out-of-range 检测，消费端会静默跳数据；必须报错/重置策略。

**失败模式 3：只支持一个 group。**

不同业务共享 topic 时互相覆盖进度；Mini Broker 按 `(group, topic, partition)` 存 cursor。

---

## 2. 架构与数据流

### 2.1 组件图

```mermaid
flowchart LR
    P[Producer] --> B[Broker]
    B --> T0[Topic orders]
    T0 --> P0[Partition 0]
    T0 --> P1[Partition 1]
    P0 --> L0[PartitionLog]
    L0 --> S0[Segment 0]
    L0 --> S1[Segment 1]
    L0 --> I[sparse index]
    C[Consumer group g] -->|fetch read| L0
    C -->|ack committed| G[Group cursor]
    G --> L0
    L0 -.retention.-> D[drop old segment]
```

### 2.2 produce / fetch / ack

```mermaid
sequenceDiagram
    participant P as Producer
    participant B as Broker
    participant L as PartitionLog
    participant C as Consumer
    participant G as Group cursor
    P->>B: produce(key,value)
    B->>B: hash(key) % partitions
    B->>L: append
    L-->>B: offset
    C->>B: fetch(group, partition, n)
    B->>G: read offset
    B->>L: read(read, n)
    L-->>B: records
    B->>G: read = last+1
    B-->>C: records
    C->>B: ack(offset)
    B->>G: committed = max(committed, offset+1)
```

### 2.3 未确认重投

```text
committed=0  read=3  pending=3
  fetch -> [0,1,2]，read=3
  ack(0) -> committed=1
  redeliver -> [1,2]（未确认）
  ack(2) -> committed=3（累积）
```

### 2.4 关键对象

| 对象 | 职责 | 生命周期 |
|---|---|---|
| `Segment` | 一段追加记录 + 稀疏索引 | segment 生命周期 |
| `PartitionLog` | 多 segment、offset、retention | partition 生命周期 |
| `Broker` | topic/partition、produce 路由 | broker 生命周期 |
| `GroupCursor` | read/committed | group 生命周期 |
| `ProduceResult` | partition + offset | 一次 produce |
| `Record` | offset/key/value/timestamp | 消息 |

### 2.5 五条不变量

1. **partition 内 offset 严格递增。**
2. **segment 内按 offset 有序，索引只指向真实记录。**
3. **fetch 推进 read，不推进 committed。**
4. **ack 推进 committed；未 ack 可重投。**
5. **retention 只删整段；删除后读旧 offset 抛 out-of-range。**

---

## 3. 源码/实现关键路径

### 3.1 `Segment::append`

```cpp
Offset Segment::append(Record record) {
    const u64 position = bytes_;
    record.offset = next_offset_++;
    bytes_ += record_size(record);
    records_.push_back(std::move(record));
    positions_.push_back(position);
    if (index_.empty() || position - index_.back().position >= index_interval_bytes_) {
        index_.push_back(IndexEntry{records_.back().offset, position});
    }
    return records_.back().offset;
}
```

### 3.2 `PartitionLog::append`

```cpp
Offset PartitionLog::append(std::string key, std::string value, i64 now_ms) {
    Record record{next_offset_, std::move(key), std::move(value), now_ms};
    const u64 size = record_size(record);
    if (segments_.empty() || segments_.back()->bytes() + size > segment_max_bytes) {
        segments_.push_back(std::make_unique<Segment>(next_offset_, index_interval_bytes));
    }
    const Offset offset = segments_.back()->append(std::move(record));
    next_offset_ = offset + 1;
    total_bytes_ += size;
    enforce_retention();
    return offset;
}
```

### 3.3 `Broker::fetch`

```cpp
auto& log = *topic(topic_name).partitions.at(partition);
auto& c = cursor(topic_name, group, partition);
if (c.read < log.earliest_offset()) throw OffsetOutOfRange();
auto records = log.read(c.read, count);
if (!records.empty()) c.read = records.back().offset + 1;
return records;
```

### 3.4 `Broker::ack`

```cpp
if (offset < c.committed || offset >= c.read) return false;
if (offset + 1 > c.committed) {
    c.committed = offset + 1;
    return true;
}
return false;
```

### 3.5 `redeliver`

```cpp
if (c.committed < log.earliest_offset()) throw OffsetOutOfRange();
if (c.read <= c.committed) return {};
return log.read(c.committed, c.read - c.committed);
```

### 3.6 运行

```bash
cd step1/week-04-messaging/day-028-mini-broker/code
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

### 3.7 14 个用例

| 组 | 用例 | 验证的不变量 |
|---|---|---|
| 路由 | `partition_for` | 同 key 稳定分区、offset 独立 |
| 写入 | `produce_offsets` | offset 递增、next/count |
| 日志 | `segment_roll` | 段满滚动、offset 连续 |
| 索引 | `segment_index` | 稀疏索引、floor lookup |
| 日志 | `log_read` | 按 offset 范围读 |
| 消费 | `fetch_ack` | read 推进、ack 推进 committed、redeliver |
| 消费 | `redeliver_unacked` | 未 ack 重投、从 committed 开始 |
| 多组 | `multiple_groups` | 组间进度独立 |
| 保留 | `retention` | 删整段、earliest 前移 |
| 保留 | `offset_out_of_range` | 旧 offset 被拒绝 |
| 恢复 | `truncate` | 截断后 offset 回退/复用 |
| 恢复 | `rebuild` | 重建索引后仍可读 |
| 多 topic | `multi_topic` | topic 独立 |
| 端到端 | `end_to_end` | 多分区 produce→fetch→ack |

### 3.8 基准（本机实测）

环境：Windows 11 + MinGW-w64 g++ 15.2，Release（`-O2`），单线程。

| 实验 | 结果 |
|---|---|
| 10 万条 produce | 13.6ms；84 个 segment |
| 10 万条 fetch | 11.8ms |
| 10 万条 ack | <1µs（游标推进） |

数字只说明量级；真实 broker 还要加上网络、批量、副本、fsync 和 group coordinator。

---

## 4. 关键设计技巧

### 技巧 1：日志 + 索引分离

- **做法**：记录在 segment，索引只存 offset → 位置。
- **为什么有效**：索引小、可重建；读大部分顺序。
- **代价**：读要 CQ/索引 + 日志两次。
- **适用边界**：按 offset 消费；随机点查用 IndexFile/DB。

### 技巧 2：read/committed 分离

- **做法**：fetch 推进 read；ack 推进 committed。
- **为什么有效**：崩溃后未 ack 可重投；正常消费不重复读。
- **代价**：需要 ack/redelivery；至少一次。
- **适用边界**：所有 at-least-once consumer。

### 技巧 3：group cursor 独立

- **做法**：`(group, topic, partition)` 一个 cursor。
- **为什么有效**：不同业务各读一份，互不影响。
- **代价**：cursor 存储/清理；group 多时元数据多。
- **适用边界**：多订阅/多消费组。

### 技巧 4：整段 retention

- **做法**：按大小删最老 segment；active 段保留。
- **为什么有效**：零碎片、O(1) 删除。
- **代价**：删除粒度粗；可能删未消费数据（out-of-range）。
- **适用边界**：按时间/大小保留；需要 key 删除用 compaction。

### 技巧 5：out-of-range 显式报错

- **做法**：read/committed 小于 earliest 抛异常。
- **为什么有效**：不静默跳数据；业务决定重置/告警。
- **代价**：消费者要处理重置策略。
- **适用边界**：retention 后仍有旧 cursor。

### 技巧 6：日志为事实来源

- **做法**：truncate/重建索引；索引坏了从日志恢复。
- **为什么有效**：索引是派生数据；日志才是持久事实。
- **代价**：恢复扫描成本。
- **适用边界**：所有日志系统。

---

## 5. 反例与边界

| 看起来对的用法 | 实际问题 | 正确做法 |
|---|---|---|
| fetch 后直接推进 committed | 崩溃丢消息 | fetch 推 read，ack 推 committed |
| 只有一个全局 cursor | 多业务互相覆盖 | 每 group/partition 独立 |
| retention 后静默读空 | 数据被删却不知道 | out-of-range 报错/重置策略 |
| 索引当事实来源 | 索引损坏丢消息 | 日志重建索引 |
| 一个 partition 无限大 | 删除/恢复/索引难 | segment 滚动 |
| 所有 key hash 到一个分区 | 热点 | 好的分区键/足够分区 |
| 不 ack 也不重投 | 消息永远 pending | redelivery/监控 |
| 认为 Mini Broker=生产 broker | 没有复制/协调/事务 | 明确边界，按需补 |

### 压力下会发生什么

- **produce 打满**：segment 快速滚动；retention 检查；磁盘。
- **consumer 慢**：pending 增长；read 推进但 committed 落后；重投多。
- **consumer 崩溃**：重启从 committed 读；重复。
- **retention 删除**：旧 cursor out-of-range；需要重置。
- **多 group**：cursor/存储/清理；最慢 group 决定磁盘保留（真实系统）。
- **单 partition 热点**：加 partition/拆 key；单分区是顺序瓶颈。
- **索引损坏**：重建；恢复期间读慢。

---

## 6. 最小实现（C++20）

> 目标：把 W4 的「日志 + 分区 + group 进度 + ack + retention」装成能跑、能测、能坏的 Mini Broker。不是生产 broker，但每条不变量都有测试。

### 6.1 文件与结构

```text
day-028-mini-broker/
├── README.md
└── code/
    ├── CMakeLists.txt
    ├── main.cpp                    # 命令行入口
    ├── demo.cpp                    # produce/fetch/ack/retention 演示
    ├── bench.cpp                   # 10 万 produce/fetch 基准
    ├── src/
    │   ├── common.hpp              # Record/Offset/ProduceResult
    │   ├── segment.hpp/.cpp        # 单段 + 稀疏索引
    │   ├── partition_log.hpp/.cpp  # 多段滚动 + retention + truncate
    │   └── broker.hpp/.cpp         # topic/partition/group/fetch/ack/redeliver
    └── tests/
        ├── test_support.hpp/.cpp
        ├── test_registry.cpp       # 14 个用例
        └── tests_broker.cpp        # 路由/日志/消费/保留/恢复
```

职责边界：`Segment` 只管一段；`PartitionLog` 只管多段；`Broker` 只管路由/group/cursor。所有文件低于 600 行（最大 `tests_broker.cpp` 164 行）。

### 6.2 produce 路由

```cpp
ProduceResult Broker::produce(topic, key, value, now) {
    auto& partitions = topic(topic).partitions; // ensure topic
    int partition = std::hash<std::string>{}(key) % partition_count_;
    Offset offset = partitions[partition]->append(key, value, now);
    return {partition, offset};
}
```

### 6.3 fetch/ack

```cpp
std::vector<Record> fetch(topic, group, partition, count) {
    auto& log = *topic(topic).partitions[partition];
    auto& c = cursor(topic, group, partition);
    if (c.read < log.earliest_offset()) throw OffsetOutOfRange();
    auto records = log.read(c.read, count);
    if (!records.empty()) c.read = records.back().offset + 1;
    return records;
}
```

### 6.4 retention/out-of-range

```cpp
void PartitionLog::enforce_retention() {
    while (total_bytes_ > retention_bytes && segments_.size() > 1) {
        total_bytes_ -= segments_.front()->bytes();
        segments_.erase(segments_.begin());
    }
}
```

### 6.5 预期输出（节选）

```text
== 1. produce ==
  offset=0 partition=0
  ...
  segments=2，bytes=162

== 2. fetch / ack / redeliver ==
  fetch=3，pending=3
  ack offset0 后 redeliver=2，committed=1

== 3. 独立 group ==
  g2 fetch=6，g committed=1，g2 committed=0

== 4. retention ==
  20 条后 earliest=19，records=1
```

### 6.6 三个实现坑

1. **fetch 后直接 commit。** 第一版 fetch 推进 committed，消费者崩溃就丢；拆成 read/committed 后，未 ack 可重投。
2. **retention 删了 active segment。** 第一版按总字节删，可能把正在写的段删掉；保留至少一个 segment。
3. **重建后索引还指向旧位置。** 截断/重建时必须重建 positions/index；否则读不到/读错。

### 6.7 生产化缺口

这个实现刻意省略了：

1. **网络协议**：produce/fetch 的真实 RPC；
2. **副本/ISR/HW/LEO**：没有 leader/follower；
3. **Producer 幂等/事务**：没有 PID/sequence；
4. **Consumer Group 协议**：没有 Join/Sync/generation/rebalance；
5. **fsync/page cache/sendfile**：内存模拟；
6. **压缩/批量**：逐条；
7. **compaction/按 key 删除**：只有 retention；
8. **元数据/协调**：单进程；
9. **监控**：lag、pending、segment、磁盘；
10. **安全**：ACL/多租户。

这些缺口不影响本课的核心不变量，但在生产环境里，每一个都可能变成事故。

---

## 7. 如何借鉴到自己的项目

### 7.1 可以复用的模式

- **append-only segment + sparse index**：日志/事件流。
- **partition + key hash**：并行与顺序。
- **read/committed 分离**：至少一次消费。
- **group cursor**：多订阅独立。
- **retention 整段删除**：低成本清理。
- **out-of-range**：显式失败，不静默跳数据。
- **日志事实来源 + 索引可重建**。

### 7.2 接口清单

```text
[ ] partition 内 offset 是否单调？
[ ] segment 是否滚动/可删除/可重建索引？
[ ] fetch 是否只推进 read，不推进 committed？
[ ] ack 是否在业务成功之后？
[ ] 未 ack 是否可重投/幂等？
[ ] group 是否独立 cursor？
[ ] retention 是否可能导致 out-of-range？如何处理？
[ ] 多 group 时最慢 cursor 是否影响保留？
[ ] 是否有 pending/lag/segment/磁盘监控？
[ ] 是否需要 producer 幂等/事务？
```

### 7.3 迁移步骤

1. **先做 append-only + offset**：单分区。
2. **加 segment + 索引**：滚动、按 offset 读。
3. **加 partition**：key 路由。
4. **加 group cursor**：fetch/ack/redeliver。
5. **加 retention/out-of-range**。
6. **加幂等/事务**：按业务需求。
7. **加复制/协调**：按可用性需求。

### 7.4 决策表

| 场景 | 建议 | 理由 |
|---|---|---|
| 事件流/日志 | append-only + offset | 顺序/重放 |
| 多消费者分工 | partition + group | 并行上限 |
| 至少一次 | read/committed + ack | 崩溃重投 |
| 恰好一次效果 | 幂等/Outbox | 传输层不够 |
| 低成本清理 | segment retention | 整段删除 |
| 按 key 删除 | compaction | retention 不够 |
| 高可用 | 副本/ISR/quorum | Mini Broker 未实现 |
| 低延迟冷读 | page cache/索引 | 预留 |

---

## 8. 练习

**基础**

1. 把 `partition_count` 改成 3，观察不同 key 的分布。
2. 把 `segment_max_bytes` 改成 80，观察 segment 数。
3. 只 fetch 不 ack，观察 pending/redeliver。

**进阶**

1. 实现 producer 幂等：PID + sequence。
2. 实现 generation/rebalance 的最小版本。
3. 实现批量 produce/fetch。
4. 实现 fsync 策略/模拟 page cache。

**挑战**

1. 设计一个 10 万 QPS、3 副本、消费 lag 监控的 Mini Broker 生产版。
2. 比较 Kafka ISR、RocketMQ 主从、Pulsar BookKeeper 的复制/一致性。
3. 写一页设计说明：如果消费者 7 天没消费，retention 该不该删？怎么处理 out-of-range？

---

## 9. 自测题

<details>
<summary>点击展开答案</summary>

1. **问题**：为什么 read 和 committed 要分开？
   **答案**：read 是下一次 fetch 的位置，fetch 就会推进；committed 是确认进度，只有 ack 才推进。分开后，崩溃时未 ack 的范围 `[committed, read)` 可以重投，避免丢。

2. **问题**：ack 之后消息会立刻删除吗？
   **答案**：本课 ack 只推进 committed；日志仍在，直到 retention 删除 segment。真实系统还要看其他 group 的进度/保留策略。

3. **问题**：retention 后旧 consumer 会怎样？
   **答案**：读取 offset 小于 earliest 时抛 OffsetOutOfRange；消费者要重置到 earliest/latest 或告警，不能静默跳过。

4. **问题**：为什么同 key 要落同 partition？
   **答案**：同 partition 内有序；同 key 落同分区才能保证这个 key 的事件顺序。跨 key 的全局顺序不保证。

5. **问题**：fetch 后、ack 前崩溃会重复吗？
   **答案**：会。committed 没推进，重启后从 committed 读，重复；业务要幂等。

6. **问题**：ack 前、fetch 前崩溃呢？
   **答案**：read/committed 都没推进，消息没被取走，重启后正常读；不丢不重（相对这次崩溃）。

7. **问题**：为什么索引不是事实来源？
   **答案**：索引可以由日志重建；日志才是记录本身。索引损坏/落后时重建索引，不能反过来相信索引删日志。

8. **问题**：Mini Broker 和 Kafka 最大差距？
   **答案**：没有副本/ISR/HW、没有 group 协议/rebalance、没有 producer 幂等/事务、没有网络/持久化/压缩；它只验证了存储/offset/消费者进度的核心不变量。

</details>

---

## 10. 模式卡片

```text
模式名称：append-only log + consumer cursor
解决什么问题：高吞吐、可重放的消费，支持多消费者组。
核心机制：partition 内 append-only segment + offset；fetch 推 read；
          ack 推 committed；未 ack 可 redeliver；retention 删整段。
代价/限制：至少一次；retention 导致 out-of-range；单分区顺序瓶颈；
          没有复制/协调/事务。
不适用场景：需要随机更新/按 key 删除/复杂查询；单机无 HA。
一个最小例子：produce 3 条 -> fetch 3 -> ack 0 -> redeliver 1,2 -> ack 2。
```

```text
模式名称：日志为事实来源 + 索引可重建
解决什么问题：索引损坏/截断后仍能恢复。
核心机制：记录在 segment，索引只存 offset->position；truncate/rebuild 可重算；
          retention 删除整段。
代价/限制：恢复扫描成本；索引重建期间读慢。
不适用场景：索引里有唯一事实（不能从日志重算）；需要瞬时恢复。
一个最小例子：truncate 3 后索引重建，append 复用 offset 3。
```

---

## 11. 下次预习

- **Day 29 · Raft 选举与日志复制**，这是 W5 的第一课。
- 下一课进入新的 week，按规则必须先有 `step1/week-05-coordination/00-primer.md`；如果还没有，下一次会先写 primer，再进入 Raft。
- 带着三个问题读：
  1. term / RequestVote / AppendEntries / commit index 如何保证日志一致？
  2. leader 崩溃、网络分区时，quorum 如何划出脑裂边界？
  3. Raft 的日志复制和 Mini Broker 的 append-only 日志有什么相同/不同？

---

## 参考资料

- 本仓库：[W4 primer](../00-primer.md)、[Day 22 Kafka 日志](../day-022-kafka-log/README.md)、[Day 24 Consumer Group](../day-024-consumer-group/README.md)、[Day 27 可靠投递](../day-027-reliable-delivery/README.md)。
- Kafka 官方文档：[Design](https://kafka.apache.org/documentation/#design)、[Consumer Configs](https://kafka.apache.org/documentation/#consumerconfigs)（访问日期 2026-12-14）。
- 本课代码：[src/](code/src/)、[tests/](code/tests/)、[main.cpp](code/main.cpp)、[CMakeLists.txt](code/CMakeLists.txt)。
