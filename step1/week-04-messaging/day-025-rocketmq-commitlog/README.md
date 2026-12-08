---
day: "25"
title: "RocketMQ：CommitLog + ConsumeQueue"
tool: "RocketMQ 5.x CommitLog / ConsumeQueue / IndexFile"
source:
  - "store/src/main/java/org/apache/rocketmq/store/CommitLog.java：putMessage、appendMessage、MappedFile"
  - "store/src/main/java/org/apache/rocketmq/store/DefaultMessageStore.java：putMessage、ReputMessageService、dispatch"
  - "store/src/main/java/org/apache/rocketmq/store/ConsumeQueue.java：putMessagePositionInfo、20B 条目"
  - "store/src/main/java/org/apache/rocketmq/store/IndexFile.java：hash slot、key/time 查询"
  - "store/src/main/java/org/apache/rocketmq/store/CommitLogDispatcher.java：BuildConsumeQueue、BuildIndex"
  - "broker/src/main/java/org/apache/rocketmq/broker/transaction/TransactionalMessageService.java：半消息/回查"
patterns:
  - "统一 CommitLog + 每队列 ConsumeQueue"
  - "物理 offset 与逻辑 queue offset"
  - "异步 dispatch（ReputMessageService）"
  - "20B 定长索引"
  - "IndexFile 按 key/时间查"
  - "事务半消息 + 回查"
  - "延迟消息 + 调度队列"
prerequisites:
  - "Day 22 Kafka 日志：追加日志、offset、索引"
  - "Day 24 Consumer Group：offset 与重复消费"
  - "W4 primer：消息队列的存储/投递语义"
estimated_minutes: 120
primary_language: "C++20"
secondary_language: "Rust"
---

# Day 25 · RocketMQ：CommitLog + ConsumeQueue

> **一句话结论**：RocketMQ 把所有 topic/queue 的消息**统一顺序写进一个 CommitLog**，再用每个 `(topic, queueId)` 的 **ConsumeQueue** 存「commitlog offset + size + tag hash」的 20 字节轻量索引；消费先查 CQ 再回 CommitLog 读 body。事务消息先写半消息、commit 后才进 CQ；延迟消息先放调度队列，到点再恢复投递。

---

## 0. 本次问题

订单 topic 有 8 个 queue，broker 每秒写入 10 万条：

- 为什么所有 queue 写一个 CommitLog，而不是每个 queue 一个文件？
- 消费者按 queue offset 拉取，怎么找到消息 body？
- CQ 只有 20 字节，tag 过滤怎么做？
- 事务消息「本地事务成功、消息没发出去」怎么避免？
- 延迟消息 30 分钟，难道要轮询 30 分钟？

五个问题对应五组机制：

1. **CommitLog**：所有消息统一追加，顺序写；
2. **ConsumeQueue**：按队列建轻量索引，记录 commitlog offset；
3. **ReputMessageService**：异步把 CommitLog 分发到 CQ/IndexFile；
4. **事务半消息**：先写 CommitLog 但不可见，commit/rollback 后再分发；
5. **延迟消息**：先调到调度队列，到点恢复原 topic/queue。

---

## 0.5 先建立直觉

### 一句话直觉

> **CommitLog 是仓库的总进货账本，ConsumeQueue 是每个货架的目录卡。**
>
> 所有供应商的货都按到达顺序记在总账本上（顺序写，快）；每个货架再抄一张小卡片：「第 12345 号货在总账本第 88 页」。消费者要拿货，先看货架卡片，再去总账本翻到那一页。卡片只有 20 字节，总账本很大；两者分开，写入只碰总账本尾部，读取只查小卡片。

### 生活类比

| RocketMQ 里的东西 | 生活里的东西 | 为什么像 |
|---|---|---|
| CommitLog | 总进货账本 | 所有 topic/queue 共享，顺序追加 |
| ConsumeQueue | 每个货架的目录卡 | 只记「货在总账本哪一页」 |
| commitlog offset | 总账本页码 | 物理位置 |
| queue offset | 货架上的第几件 | 逻辑消费位置 |
| 20B CQ entry | 一张小卡片 | offset(8)+size(4)+tag hash(8) |
| ReputMessageService | 抄卡片的文员 | 异步把总账本转成目录卡 |
| IndexFile | 按关键词查的索引 | key/time -> commitlog offset |
| 半消息 | 未盖章的订单 | 写入总账本，但货架不收货 |
| commit/rollback | 盖章/作废 | 决定是否进 CQ |
| 延迟消息 | 定时发货单 | 到点才上架 |
| 刷盘 | 账本是否立刻落盘 | 同步/异步 flush |

### 只需要记住三个词

1. **CommitLog**：唯一事实来源，所有消息顺序追加。
2. **ConsumeQueue**：派生索引，按队列记录 commitlog offset。
3. **dispatch**：把 CommitLog 转成 CQ/Index 的异步过程；它允许短暂「已写入但不可消费」。

### 第一遍可以先跳过

- `MappedFile`/`MappedFileQueue` 的 mmap/flush 细节；
- `ReputMessageService` 的 sleep/批量/位点；
- 事务回查的状态机、延迟级别表；
- 本文第 6 节的 C++ 实现和基准代码。

第一遍只读：**0.5、1、2、4、5**，能画出「producer → CommitLog → Reput → CQ → consumer → CommitLog body」的图，并能解释“为什么写一个日志、读两张表”，就够了。

### 先和 Kafka 摆在一起

```text
Kafka：
  每个 partition 一个 log（多个 segment）
  offset 是 partition 内逻辑位置
  consumer 直接按 offset 读 partition log

RocketMQ：
  所有 queue 共享一个 CommitLog（多个 1GB 文件）
  每个 queue 一个 ConsumeQueue（20B 条目）
  consumer 先读 CQ 得到 commitlog offset，再回 CommitLog 读 body
```

Kafka 的 partition log 本身既是存储又是索引；RocketMQ 把「存储」和「队列索引」拆开。代价是多一次 dispatch/索引维护，收益是写入可以完全顺序、所有 queue 共享 IO。

---

## 1. 设计背景：约束从哪里来

### 1.1 为什么所有 queue 写一个 CommitLog

如果每个 queue 一个文件：

- 1000 个 queue -> 1000 个文件同时写，随机 IO/碎片；
- 每个文件都要单独刷盘/滚动/复制；
- 小 queue 的文件很小，元数据/句柄成本高；
- 跨 queue 的顺序写入无法合并。

统一 CommitLog：

- 所有消息顺序追加到同一个文件队列；
- 写入只碰最后一个文件尾部，顺序 IO；
- 文件按 1GB 滚动，删除按文件；
- 每个 queue 的消费索引用 CQ 单独维护。

代价：

- 消费要两次读（CQ + CommitLog）；
- CQ 是派生数据，需要异步 dispatch；
- CQ 落后时消费者看不到最新消息。

### 1.2 为什么 CQ 只有 20 字节

CQ 条目只需要回答「消息 body 在哪」：

```text
commitlog offset (8B)
size             (4B)
tag hash         (8B)
= 20B
```

- 不存 topic/queue：文件路径已经表达了；
- 不存 body：body 在 CommitLog；
- tag hash 用于快速过滤：先比 hash，命中再取 body 做精确匹配；
- 固定长度 -> 可以用 `queueOffset * 20` 直接定位，不需要解析变长记录。

### 1.3 为什么需要 dispatch

CommitLog 写入成功后，CQ 不是同一次写：

- `putMessage` 只负责 CommitLog append + flush；
- `ReputMessageService` 后台线程从 `reputFromOffset` 读 CommitLog，构造 `DispatchRequest`；
- `CommitLogDispatcherBuildConsumeQueue` 写 CQ；
- `CommitLogDispatcherBuildIndex` 写 IndexFile。

所以存在一个短暂窗口：

```text
CommitLog 已写入
  -> CQ 还没 dispatch
  -> 消费者按 queue offset 还看不到
```

这不是丢消息，是「可见性延迟」；broker 重启后可以从 CommitLog 重建 CQ。

### 1.4 为什么需要 queue offset

同一个 queue 内，消费者需要连续的位置：

```text
queue 0:
  queueOffset 0 -> commitlog 100
  queueOffset 1 -> commitlog 340
  queueOffset 2 -> commitlog 900
```

- `commitlog offset` 是物理位置，可能有空洞（其他 queue 的消息夹在中间）；
- `queue offset` 是逻辑位置，连续，消费者用它提交进度；
- CQ 条目按 queue offset 顺序追加，消费时顺序读。

### 1.5 为什么事务消息要半消息

本地事务和发消息是两个系统：

```text
1. 本地事务提交成功
2. 发消息失败/进程崩溃
-> 订单状态变了，消息没发
```

RocketMQ 的 half message：

1. producer 先发 half message（CommitLog 写入，但 CQ 不建，消费者不可见）；
2. broker 返回 half offset；
3. producer 执行本地事务；
4. 本地事务成功 -> 发 commit；失败 -> 发 rollback；
5. broker 收到 commit 才 dispatch 到 CQ；rollback 则标记作废；
6. 如果 broker 没收到 commit/rollback，会回查 producer 的本地事务状态。

这解决「本地事务成功但消息没发」的窗口，但 producer 的回查接口必须幂等/可查询。

### 1.6 为什么延迟消息要调度队列

延迟 30 分钟的消息不能一直占着原 queue 的消费位置（否则后面的消息被堵）。RocketMQ 把延迟消息先写到调度 topic 的 CQ，按延迟级别分组；`ScheduleMessageService` 到点后把消息恢复原 topic/queue，重新 deliver。

### 1.7 关键约束

| 约束 | 具体表现 | 对设计的影响 |
|---|---|---|
| 吞吐 | 所有 queue 共享顺序写 | CommitLog 单写点 |
| 读放大 | 消费要读 CQ + CommitLog | CQ 尽量小、cache 友好 |
| 可见性 | dispatch 异步 | 写入后短暂不可消费 |
| 顺序 | 同 queue 内 CQ 顺序 | 同 queue 单写者 |
| 事务 | 本地事务与消息 | 半消息 + 回查 |
| 延迟 | 不能阻塞原 queue | 调度 topic/级别 |
| 恢复 | CQ 可重建 | CommitLog 是事实来源 |
| 容量 | 1GB 文件滚动 | 删除按文件/保留时间 |

### 1.8 三个真实失败模式

**失败模式 1：把 CQ 当事实来源。**

CQ 丢失/损坏时，如果直接相信 CQ，会丢消息；正确是从 CommitLog 重建 CQ/Index。

**失败模式 2：事务消息 commit 前就消费。**

half message 如果被 dispatch 到 CQ，消费者可能看到未提交的事务；必须在 commit 后才进 CQ。

**失败模式 3：延迟消息阻塞原队列。**

把延迟消息直接放在原 queue，消费者会卡在“还没到时间”的消息上；必须调度到独立队列，到点再恢复。

---

## 2. 架构与数据流

### 2.1 组件图

```mermaid
flowchart LR
    P[Producer] --> CL[CommitLog<br/>1GB files]
    CL --> R[ReputMessageService]
    R --> CQ[ConsumeQueue<br/>topic/queue/20B entries]
    R --> IDX[IndexFile<br/>key/time -> offset]
    C[Consumer] -->|pull queue offset| CQ
    CQ -->|commitlog offset| CL
    C -->|body| C
    CL -.transaction half.-> TX[Transaction Service]
    TX -->|commit| R
    CL -.delay.-> SCH[Schedule Queue]
    SCH -->|due| R
```

### 2.2 写入路径

```mermaid
sequenceDiagram
    participant P as Producer
    participant B as Broker
    participant CL as CommitLog
    participant R as ReputMessageService
    participant CQ as ConsumeQueue
    P->>B: SendMessage
    B->>CL: append(message)
    CL-->>B: commitlog offset
    B-->>P: SendResult(offset)
    R->>CL: read from reputFromOffset
    R->>CQ: append 20B entry
    Note over CQ: 消费者现在才能按 queue offset 看到
```

### 2.3 消费路径

```mermaid
sequenceDiagram
    participant C as Consumer
    participant B as Broker
    participant CQ as ConsumeQueue
    participant CL as CommitLog
    C->>B: Pull(queue, queueOffset)
    B->>CQ: read entries at queueOffset
    CQ-->>B: [commitlog offset, size, tag hash]
    B->>CL: read body by commitlog offset
    CL-->>B: message body
    B-->>C: messages
```

### 2.4 事务与延迟

```mermaid
stateDiagram-v2
    [*] --> Half: put half message
    Half --> Committed: commit
    Half --> RolledBack: rollback
    Half --> Half: check back
    Committed --> Dispatched: Reput -> CQ
    RolledBack --> [*]
    Dispatched --> [*]
```

```text
延迟消息：
  put(delayLevel=5) -> SCHEDULE_TOPIC_XXXX/queueId
  ScheduleMessageService 到点
  -> 恢复原 topic/queue
  -> Reput -> CQ -> 消费者可见
```

### 2.5 关键对象

| 对象 | 职责 | 生命周期 |
|---|---|---|
| `CommitLog` | 所有消息顺序追加，1GB 文件滚动 | broker 生命周期 |
| `MappedFile` | 单文件 mmap、读写、flush | 文件生命周期 |
| `ConsumeQueue` | 每 topic/queue 的 20B 索引 | queue 生命周期 |
| `IndexFile` | key/time -> commitlog offset | 文件生命周期 |
| `ReputMessageService` | CommitLog -> CQ/Index 异步分发 | broker 生命周期 |
| `DispatchRequest` | 一次 dispatch 的元数据 | 一次 dispatch |
| `TransactionalMessageService` | 半消息/commit/rollback/回查 | 事务生命周期 |
| `ScheduleMessageService` | 延迟消息到点恢复 | 延迟生命周期 |

### 2.6 五条不变量

1. **CommitLog 是事实来源，CQ/Index 是可重建的派生数据。**
2. **同一 queue 的 CQ 条目按 queue offset 连续递增。**
3. **CQ 的 commitlog offset 必须指向完整消息。**
4. **half message 在 commit 前不能进 CQ。**
5. **延迟消息在到点前不能进原 queue 的 CQ。**

---

## 3. 源码关键路径（RocketMQ 5.x）

### 3.1 `CommitLog.putMessage`

`CommitLog` 由多个 1GB 的 `MappedFile` 组成：

- `MappedFileQueue` 管理文件列表；
- `MappedFile` 持有 mmap 的 `ByteBuffer`；
- `putMessage` 找最后一个文件，`appendMessage` 写入；
- 写满 -> 新建下一个文件；
- 根据 `FlushDiskType` 决定同步/异步刷盘。

简化：

```java
public PutMessageResult putMessage(MessageExtBrokerInner msg) {
    MappedFile mappedFile = this.mappedFileQueue.getLastMappedFile();
    AppendMessageResult result = mappedFile.appendMessage(msg, this.appendMessageCallback, ...);
    return new PutMessageResult(PutMessageStatus.PUT_OK, result);
}
```

消息格式包含：

- TOTALSIZE、MAGICCODE、BODYCRC；
- QUEUEID、FLAG、QUEUEOFFSET、PHYSICALOFFSET；
- SYSFLAG、BORNTIMESTAMP、BORNHOST；
- STORETIMESTAMP、STOREHOSTADDRESS；
- RECONSUMETIMES、PreparedTransactionOffset；
- BODY、TOPIC、PROPERTIES。

### 3.2 `DefaultMessageStore.putMessage`

`DefaultMessageStore` 负责：

1. 校验消息（topic/queue/body size）；
2. 调用 `CommitLog.putMessage`；
3. 返回 `PutMessageResult`；
4. 唤醒 `ReputMessageService` 做 dispatch。

`ReputMessageService`：

```java
while (!stopped) {
    doReput();
    Thread.sleep(1);
}
```

`doReput` 从 `reputFromOffset` 读 CommitLog，构造 `DispatchRequest`，依次调用：

- `CommitLogDispatcherBuildConsumeQueue`；
- `CommitLogDispatcherBuildIndex`。

### 3.3 `ConsumeQueue.putMessagePositionInfo`

CQ 条目固定 20B：

```java
public boolean putMessagePositionInfo(long offset, int size, long tagsCode, long cqOffset) {
    this.byteBufferIndex.putLong(offset);   // commitlog offset
    this.byteBufferIndex.putInt(size);      // message size
    this.byteBufferIndex.putLong(tagsCode); // tag hash
    ...
}
```

- 文件按 `topic/queueId` 分目录；
- 每个文件默认 30 万条（约 6MB）；
- 消费时 `queueOffset * 20` 定位；
- `tagsCode` 是 tag 的 hash，先过滤再读 body 精确匹配。

### 3.4 `IndexFile`

`IndexFile` 支持按 key 或时间查：

- 固定头 + hash slot 数组 + index entry 数组；
- entry 包含 key hash、commitlog offset、timestamp；
- 查询：hash -> slot -> 链表 -> 过滤时间/精确 key。

它和 CQ 的区别：

- CQ 按 queue offset 顺序，服务消费；
- IndexFile 按 key/time 随机查，服务问题排查/按 key 查消息。

### 3.5 事务消息

`TransactionalMessageService`：

1. producer 发 half message（`PROPERTY_TRANSACTION_PREPARED=true`）；
2. broker 存 CommitLog，但不 dispatch 到 CQ；
3. producer 执行本地事务，发 commit/rollback；
4. commit -> 把 half message 恢复为普通消息，dispatch；
5. rollback -> 标记删除/不 dispatch；
6. broker 定时回查 producer 的本地事务状态。

关键：**half message 已经在 CommitLog 里，但消费者不可见**；commit 是“放行”，不是“再写一次消息”。

### 3.6 延迟消息

RocketMQ 延迟消息：

- producer 设置 `delayLevel`；
- broker 把消息写入 `SCHEDULE_TOPIC_XXXX` 的对应 queue；
- `ScheduleMessageService` 按级别定时扫描；
- 到点后恢复原 topic/queue，重新写入 CommitLog（或更新属性）并 dispatch。

消费者看不到调度 topic；它只看到到点后的原 topic 消息。

### 3.7 文件滚动与删除

- CommitLog 文件默认 1GB；
- CQ 文件默认 30 万条；
- 删除按文件 + 保留时间（`fileReservedTime`）；
- CommitLog 删除要考虑 CQ 的最小 offset：不能被消费的消息不能先删。

### 3.8 配置地图

| 配置 | 默认 | 作用 | 调大的代价 |
|---|---|---|---|
| `mapedFileSizeCommitLog` | 1GB | CommitLog 文件大小 | 删除粒度/恢复 |
| `mapedFileSizeConsumeQueue` | 30 万条 | CQ 文件条目 | 单文件大小 |
| `flushDiskType` | ASYNC_FLUSH | 同步/异步刷盘 | 持久性/延迟 |
| `flushInterval` | 500ms | 异步刷盘间隔 | 丢失窗口 |
| `fileReservedTime` | 72h | 文件保留 | 磁盘 |
| `deleteWhen` | 04:00 | 删除检查时间 | 磁盘 |
| `transactionTimeOut` | 6s | 半消息回查 | 事务延迟 |
| `transactionCheckMax` | 15 | 最大回查次数 | 僵尸半消息 |
| `messageDelayLevel` | 18 级 | 延迟级别 | 延迟精度 |

### 3.9 语言对照

- **Kafka**：partition log 同时是存储和索引；offset 是 partition 内逻辑位置。
- **Pulsar**：BookKeeper ledger 存消息，broker 管 cursor；存算分离。
- **RabbitMQ**：queue 文件 + index；没有 CommitLog/CQ 分层。
- **C++**：RocketMQ 客户端 C++（`rocketmq-client-cpp`）；broker 是 Java。
- **Rust**：`rocketmq-rust` 等社区实现；核心仍是 CommitLog + CQ。

---

## 4. 关键设计技巧

### 技巧 1：统一 CommitLog 顺序写

- **做法**：所有 queue 共享一个追加日志，1GB 文件滚动。
- **为什么有效**：顺序 IO；所有 queue 的写入合并；文件级删除。
- **代价**：单写点；消费要二次读；CQ 派生。
- **适用边界**：高吞吐消息；queue 数多、单 queue 不大。

### 技巧 2：20B 定长 CQ

- **做法**：commitlog offset(8)+size(4)+tag hash(8)，按 queue offset 连续。
- **为什么有效**：`queueOffset*20` 直接定位；索引小、cache 友好；tag 先过滤。
- **代价**：CQ 是派生数据；tag hash 冲突要读 body 精确匹配。
- **适用边界**：按 queue 顺序消费；随机 key 查询用 IndexFile。

### 技巧 3：异步 dispatch

- **做法**：CommitLog 写成功即返回；后台 Reput 线程构建 CQ/Index。
- **为什么有效**：写入不被索引维护阻塞；CQ 可批量/顺序构建。
- **代价**：可见性延迟；CQ 落后时消费者看不到最新消息；需要重建机制。
- **适用边界**：高吞吐写入；能接受短暂延迟。

### 技巧 4：半消息 + 回查

- **做法**：先写 half message（不可见），本地事务后 commit/rollback；超时回查。
- **为什么有效**：解决“本地事务成功、消息没发”的窗口；commit 只放行，不重写。
- **代价**：回查接口要幂等/可查询；半消息占空间；回查次数有限。
- **适用边界**：本地事务 + 消息最终一致；跨系统仍要业务幂等。

### 技巧 5：延迟消息调度队列

- **做法**：延迟消息先写调度 topic，按级别排队，到点恢复原 topic。
- **为什么有效**：不阻塞原 queue；按级别批量扫描，成本低。
- **代价**：延迟精度受扫描间隔影响；调度 topic 额外存储。
- **适用边界**：固定延迟级别；任意时间延迟需要时间轮/定时器。

### 技巧 6：CommitLog 为事实来源

- **做法**：CQ/Index 可从 CommitLog 重建。
- **为什么有效**：索引损坏不丢消息；恢复时先读 CommitLog。
- **代价**：重建要扫描大量日志；需要校验最后一条完整消息。
- **适用边界**：所有“日志 + 派生索引”系统。

---

## 5. 反例与边界

| 看起来对的用法 | 实际问题 | 正确做法 |
|---|---|---|
| 把 CQ 当唯一存储 | CQ 损坏就丢消息 | CommitLog 为事实来源，CQ 可重建 |
| 写完 CommitLog 立刻假设可消费 | dispatch 还没完成 | 接受可见性延迟/等待 CQ |
| 每个 queue 一个文件 | 随机 IO/句柄爆炸 | 统一 CommitLog + CQ |
| CQ 存完整消息 | 索引膨胀 | 只存 offset/size/tag hash |
| 事务消息直接进 CQ | 消费者看到未提交 | 半消息不 dispatch，commit 后放行 |
| 延迟消息放原 queue | 阻塞后续消息 | 调度 topic/独立队列 |
| 删除 CommitLog 不看 CQ | 删掉未消费消息 | 按最小 CQ offset/保留时间删除 |
| 同步刷盘换吞吐 | 延迟高 | 按业务选 sync/async |
| tag hash 命中就返回 | hash 冲突 | 读 body 精确匹配 tag |
| 认为 dispatch 是同步的 | 测试/监控误判 | 监控 reput lag |

### 压力下会发生什么

- **写入打满**：CommitLog 文件快速滚动；flush 跟不上 -> 脏页/延迟。
- **CQ 落后**：消费者看不到最新消息；reput lag 增长；需要监控/扩容。
- **消费落后**：CQ 读旧文件；CommitLog 被 retention 删除 -> `OffsetOutOfRange`。
- **事务回查堆积**：半消息占空间；回查次数用完 -> 需要人工/告警。
- **延迟消息量大**：调度 topic 压力；到点集中恢复 -> 尖峰。
- **文件删除**：CommitLog 删除必须考虑 CQ 最小 offset；否则丢未消费消息。
- **broker 崩溃**：CQ/Index 可能落后；重启后从 CommitLog 重建。

---

## 6. 最小实现（C++20）

> 目标：把「CommitLog 统一追加 + ConsumeQueue 20B 索引 + 异步 dispatch + IndexFile + 半消息 + 延迟消息 + 重建」做成能跑、能测、能破坏的小系统。不是 RocketMQ broker，但每条不变量都有测试。

### 6.1 文件与结构

```text
day-025-rocketmq-commitlog/
├── README.md
└── code/
    ├── CMakeLists.txt
    ├── main.cpp                    # 命令行入口
    ├── demo.cpp                    # CommitLog/CQ/事务/延迟/Index 演示
    ├── bench.cpp                   # 10 万写入/拉取/查询/重建
    ├── src/
    │   ├── common.hpp              # Message：物理 offset/queue offset/半消息
    │   ├── commit_log.hpp/.cpp     # 统一追加日志
    │   ├── consume_queue.hpp/.cpp  # 每队列 20B 索引
    │   ├── index_file.hpp/.cpp     # key -> commitlog offset
    │   └── broker.hpp/.cpp         # put/dispatch/pull/commit/rollback/delay
    └── tests/
        ├── test_support.hpp/.cpp
        ├── test_registry.cpp       # 14 个用例
        └── tests_store.cpp         # 日志/CQ/事务/延迟/重建
```

职责边界：`CommitLog` 只负责物理追加；`ConsumeQueue` 只负责队列索引；`IndexFile` 只负责 key 查询；`Broker` 负责编排/事务/延迟。所有文件低于 600 行（最大 `tests_store.cpp` 176 行，`broker.cpp` 158 行）。

### 6.2 CommitLog 追加

```cpp
Offset CommitLog::append(Message message) {
    const Offset offset = static_cast<Offset>(messages_.size());
    message.commitlog_offset = offset;
    message.size = message_size(message);
    bytes_ += message.size;
    messages_.push_back(std::move(message));
    return offset;
}
```

### 6.3 ConsumeQueue 20B 条目

```cpp
CQEntry ConsumeQueue::append(const Message& message) {
    QueueKey key{message.topic, message.queue_id};
    auto& queue = queues_[key];
    CQEntry entry{message.commitlog_offset, message.size, tags_code(message.tags),
                  static_cast<std::int64_t>(queue.size())};
    queue.push_back(entry);
    return entry;
}
```

### 6.4 dispatch

```cpp
bool Broker::dispatch(Message& message, i64 now_ms) {
    if (message.dispatched || message.prepared || message.rolled_back) return false;
    if (message.deliver_at_ms > now_ms) return false;
    const CQEntry entry = consumequeue_.append(message);
    message.queue_offset = entry.queue_offset;
    message.dispatched = true;
    index_.add(message.key, message.commitlog_offset);
    return true;
}
```

### 6.5 事务半消息

```cpp
Offset Broker::put_prepared(...) {
    Message message{...};
    message.prepared = true;   // 只写 CommitLog，不 dispatch
    return commitlog_.append(std::move(message));
}

bool Broker::commit(Offset offset, i64 now_ms) {
    Message& message = commitlog_.at(offset);
    if (!message.prepared || message.rolled_back) return false;
    message.prepared = false;
    return dispatch(message, now_ms);
}
```

### 6.6 延迟消息

```cpp
Offset Broker::put_delayed(..., i64 deliver_at_ms) {
    Message message{...};
    message.deliver_at_ms = deliver_at_ms;
    return commitlog_.append(std::move(message));
}

std::size_t Broker::advance(i64 now_ms) {
    // 遍历未 dispatch 的消息，到点的 dispatch 到 CQ
}
```

### 6.7 运行

```bash
cd step1/week-04-messaging/day-025-rocketmq-commitlog/code
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

其他入口：

```bash
./build/rocketmq_demo --demo
./build/rocketmq_demo --bench
./build/rocketmq_demo --list
./build/rocketmq_demo --case transaction_commit
```

### 6.8 预期输出（节选）

```text
== 1. CommitLog 统一追加 ==
  commitlog offset=0 -> queue=0 CQ size=1
  commitlog offset=1 -> queue=1 CQ size=1
  commitlog offset=2 -> queue=0 CQ size=2
  commitlog bytes=261，CQ total=3

== 2. 消费：CQ -> CommitLog ==
  queue=0 queue_offset=0 body=body-0
  queue=0 queue_offset=1 body=body-2

== 3. 事务半消息 ==
  half offset=3，CQ=2（不可见）
  commit 后 CQ=3
  rollback 后 query(tx-2)=0

== 4. 延迟消息 ==
  now CQ=1，advance(+100)=1，after CQ=2

== 5. IndexFile 按 key 查 ==
  order-1001 命中 1 条
```

### 6.9 14 个用例

| 组 | 用例 | 验证的不变量 |
|---|---|---|
| CommitLog | `commitlog_append` | 统一追加、物理 offset 连续 |
| CommitLog | `commitlog_read` | 按 offset/范围读 |
| CQ | `consumequeue_append` | 20B 条目、queue offset、tag hash |
| dispatch | `dispatch` | 写入后 CQ 可见 |
| 消费 | `pull` | CQ -> CommitLog body |
| 过滤 | `tag_filter` | tag 过滤 |
| 索引 | `index_lookup` | key -> 多条消息 |
| 多队列 | `multi_queue` | 每个 queue 独立 CQ |
| 幂等 | `dispatch_idempotent` | 重复 dispatch 不重复 |
| 恢复 | `rebuild` | 从 CommitLog 重建 CQ/Index |
| 事务 | `transaction_commit` | 半消息 commit 后才可见 |
| 事务 | `transaction_rollback` | rollback 不进 CQ |
| 延迟 | `delay` | 到点才可见 |
| 顺序 | `prepared_order` | CQ 顺序按 commit 顺序 |

### 6.10 基准（本机实测）

环境：Windows 11 + MinGW-w64 g++ 15.2，Release（`-O2`），单线程。

| 实验 | 结果 |
|---|---|
| 10 万条 put | 38.5ms；CommitLog 10.39MB；CQ 10 万条 |
| queue0 前 10000 条 pull | 2.7ms |
| 按 key 查询 | 2µs |
| 从 CommitLog 重建 CQ | 31.2ms |

数字只说明量级；真实 RocketMQ 还要加上 mmap/flush、网络、主从同步和 CQ 多文件。

### 6.11 三个实现坑

1. **把 CQ 当事实来源。** 第一版重启只恢复 CQ，CQ 损坏/落后就丢消息；正确是从 CommitLog 重建，CQ 只是派生索引。
2. **半消息先 dispatch 再 commit。** 第一版 `put_prepared` 也调用 dispatch，消费者看到未提交事务；必须 `prepared` 时跳过，commit 后再 dispatch。
3. **延迟消息占用原 queue 的 queue offset。** 第一版延迟消息也进原 CQ，消费者卡在“未到点”的消息上；必须调度到独立队列/到点再 dispatch。

### 6.12 生产化缺口

这个实现刻意省略了：

1. **mmap/文件滚动**：用内存 vector，没有 1GB MappedFile；
2. **刷盘**：没有 sync/async flush、page cache；
3. **真实消息格式**：没有 CRC、properties、host、reconsumeTimes；
4. **异步 Reput 线程**：同步 dispatch，没有 reput lag；
5. **多文件 CQ**：单 vector，没有 30 万条文件滚动；
6. **IndexFile 真实结构**：只有 map，没有 hash slot/时间过滤；
7. **事务回查**：没有定时回查/最大次数；
8. **延迟级别**：没有 18 级调度 topic；
9. **主从复制/HA**：没有 DLedger/同步复制；
10. **监控**：没有 reput lag、flush 延迟、CQ 文件数、事务堆积。

这些缺口不影响本课的核心不变量，但在生产环境里，每一个都可能变成事故。

---

## 7. 如何借鉴到自己的项目

### 7.1 可以复用的模式

- **统一追加日志 + 每队列索引**：写入顺序化，读取按索引。
- **物理 offset + 逻辑 offset 分离**：commitlog offset vs queue offset。
- **20B 定长索引**：小、cache 友好、可计算位置。
- **异步 dispatch**：写入与索引维护解耦。
- **派生索引可重建**：日志为事实来源。
- **半消息 + 回查**：本地事务与消息的最终一致。
- **延迟调度队列**：不阻塞主队列。

### 7.2 接口清单

```text
[ ] CommitLog 是否顺序追加、按文件滚动？
[ ] CQ 是否只存 offset/size/tag hash，而不是完整消息？
[ ] queue offset 是否连续、可提交？
[ ] dispatch 是否异步？reput lag 是否监控？
[ ] CQ/Index 损坏能否从 CommitLog 重建？
[ ] 事务半消息是否在 commit 前不可见？
[ ] 回查接口是否幂等/可查询？
[ ] 延迟消息是否独立调度，不阻塞原 queue？
[ ] 删除是否考虑 CQ 最小 offset？
[ ] 刷盘策略是否匹配可靠性要求？
```

### 7.3 迁移步骤

1. **先做 CommitLog**：顺序追加、offset、文件滚动。
2. **加 CQ**：每 queue 20B 条目，queue offset。
3. **加 dispatch**：先同步，再异步 + 位点。
4. **加消费**：CQ -> CommitLog body。
5. **加 IndexFile**：key 查询。
6. **加事务/延迟**：半消息、回查、调度队列。
7. **加恢复/监控**：重建、reput lag、flush 延迟。

### 7.4 决策表

| 场景 | 建议 | 理由 |
|---|---|---|
| 高吞吐、多 queue | CommitLog + CQ | 顺序写、共享 IO |
| 按 key 查消息 | IndexFile | CQ 只按 queue offset |
| 本地事务 + 消息 | 半消息 + 回查 | 最终一致 |
| 固定延迟 | 延迟级别/调度队列 | 不阻塞主队列 |
| 任意时间延迟 | 时间轮/定时器 | 延迟级别粒度粗 |
| 不能丢 | 同步刷盘/主从 | async 有窗口 |
| 随机点查 | DB/IndexFile | CQ 不是点查索引 |

---

## 8. 练习

**基础**

1. 把消息写进两个 queue，观察 commitlog offset 和 queue offset 的差别。
2. 调用 `dispatch_all` 两次，确认不会重复 CQ。
3. 用 `put_prepared` + `commit`/`rollback`，观察 CQ 变化。

**进阶**

1. 实现 CQ 文件按 30 万条滚动。
2. 实现真实 IndexFile：hash slot + 冲突链 + 时间过滤。
3. 实现延迟级别表（1s/5s/10s/30s/1m...），按级别调度。
4. 实现事务回查：定时扫描半消息，调用 producer 检查接口。

**挑战**

1. 设计一个 10 万 QPS、1 亿条/天、保留 3 天的 RocketMQ 存储方案：CommitLog/CQ 文件大小、刷盘、删除、监控。
2. 比较 RocketMQ CommitLog+CQ、Kafka partition log、Pulsar ledger 的写入/读取放大。
3. 写一页设计说明：事务消息回查失败/超时，业务如何保证最终一致？

---

## 9. 自测题

<details>
<summary>点击展开答案</summary>

1. **问题**：为什么 RocketMQ 所有 queue 共享一个 CommitLog？
   **答案**：所有消息顺序追加，避免每 queue 一个文件的随机 IO/句柄爆炸；文件级滚动/删除简单。代价是消费要 CQ + CommitLog 两次读，CQ 是派生索引。

2. **问题**：ConsumeQueue 的 20 字节分别是什么？
   **答案**：8B commitlog offset、4B message size、8B tag hash。按 queue offset 连续存放，`queueOffset*20` 可直接定位。

3. **问题**：commitlog offset 和 queue offset 有什么区别？
   **答案**：commitlog offset 是消息在统一日志里的物理位置；queue offset 是消息在某个 topic/queue 的 CQ 里的逻辑下标，连续、用于消费进度。

4. **问题**：为什么写入 CommitLog 后消费者不一定立刻能看到？
   **答案**：CQ 由 ReputMessageService 异步 dispatch；写入成功只代表 CommitLog 落了，CQ 还没建好，存在可见性延迟。

5. **问题**：CQ 损坏了怎么办？
   **答案**：从 CommitLog 重建。CommitLog 是事实来源，CQ/Index 是派生数据；重建时扫描 CommitLog，重新 append CQ/Index。

6. **问题**：事务半消息为什么不能直接进 CQ？
   **答案**：半消息代表本地事务还没确定；如果消费者看到，可能处理一个最终会 rollback 的消息。必须 commit 后才 dispatch。

7. **问题**：延迟消息为什么不放原 queue？
   **答案**：会阻塞原 queue 的消费位置（后面的消息被“未到点”的消息挡住）；应放独立调度队列，到点再恢复原 topic/queue。

8. **问题**：RocketMQ 的 IndexFile 和 ConsumeQueue 分别服务什么查询？
   **答案**：CQ 服务按 queue offset 顺序消费；IndexFile 服务按 key/时间随机查消息（问题排查、消息轨迹）。

</details>

---

## 10. 模式卡片

```text
模式名称：统一 CommitLog + 每队列 ConsumeQueue
解决什么问题：多 queue 高吞吐写入，同时支持按队列顺序消费。
核心机制：所有消息顺序追加 CommitLog；每 queue 建 20B CQ（commitlog offset/size/tag hash）；
          消费先查 CQ 再回 CommitLog 读 body。
代价/限制：两次读；CQ 是派生数据；dispatch 有可见性延迟；单写点。
不适用场景：随机点查/复杂查询；需要每 queue 独立文件的场景。
一个最小例子：commitlog offset=2 -> queue0 CQ[1] -> 回 CommitLog 读 body。
```

```text
模式名称：半消息 + 回查
解决什么问题：本地事务成功但消息发送失败/进程崩溃。
核心机制：先写 half message（不可见）；本地事务后 commit/rollback；
          broker 超时回查 producer 的本地事务状态。
代价/限制：回查接口要幂等/可查询；半消息占空间；回查次数有限。
不适用场景：无法查询本地事务状态；跨系统无幂等。
一个最小例子：half -> 本地事务成功 -> commit -> CQ -> 消费者可见。
```

---

## 11. 下次预习

- **Day 26 · Pulsar：存算分离与 BookKeeper**。
- 带着三个问题读：
  1. Pulsar 的 broker 为什么不存消息？BookKeeper ledger 如何保证复制？
  2. topic partition 与 ledger/segment 的关系？
  3. tiered storage 如何把冷数据下沉到对象存储？
- 回看本文的 2.1 和 3.4：RocketMQ 用 CommitLog+CQ 做“存储/索引分离”，Pulsar 把“存储”进一步拆到 BookKeeper，思路可以对照。

---

## 参考资料

- RocketMQ 官方文档：[Message Storage](https://rocketmq.apache.org/docs/featureBehavior/10messagestorage/)、[Transaction Message](https://rocketmq.apache.org/docs/featureBehavior/04transactionmessage/)、[Delay Message](https://rocketmq.apache.org/docs/featureBehavior/02delaymessage/)（访问日期 2026-12-08）。
- RocketMQ 源码：`store/src/main/java/org/apache/rocketmq/store/CommitLog.java`、`ConsumeQueue.java`、`IndexFile.java`、`DefaultMessageStore.java`（访问日期 2026-12-08）。
- RocketMQ 源码：[CommitLog.java](https://github.com/apache/rocketmq/blob/master/store/src/main/java/org/apache/rocketmq/store/CommitLog.java)、[ConsumeQueue.java](https://github.com/apache/rocketmq/blob/master/store/src/main/java/org/apache/rocketmq/store/ConsumeQueue.java)。
- 阿里云开发者社区：[RocketMQ 消息存储](https://developer.aliyun.com/article/1659782)（访问日期 2026-12-08）。
- 本仓库：[W4 primer](../00-primer.md)、[Day 22 Kafka 日志](../day-022-kafka-log/README.md)、[Day 24 Consumer Group](../day-024-consumer-group/README.md)。
- 本课代码：[src/](code/src/)、[tests/](code/tests/)、[main.cpp](code/main.cpp)、[CMakeLists.txt](code/CMakeLists.txt)。
