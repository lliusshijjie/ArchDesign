---
day: "22"
title: "Kafka 日志：分段、稀疏索引与零拷贝"
tool: "Kafka 3.x Log / LogSegment / OffsetIndex / FileRecords"
source:
  - "core/src/main/scala/kafka/log/Log.scala：append、roll、deleteOldSegments、loadSegments"
  - "core/src/main/scala/kafka/log/LogSegment.scala：append、read、recover、offsetIndex"
  - "core/src/main/scala/kafka/log/OffsetIndex.scala：mmap、append、lookup"
  - "clients/src/main/java/org/apache/kafka/common/record/FileRecords.java：writeTo"
  - "clients/src/main/java/org/apache/kafka/common/record/TransferableRecords.java：transferTo / sendfile"
  - "Kafka 配置：log.segment.bytes、log.index.interval.bytes、log.retention.*、log.flush.*"
patterns:
  - "追加日志（append-only log）"
  - "按大小/时间滚动的 segment"
  - "稀疏 offset 索引 + 二分 + 顺序扫"
  - "OS page cache"
  - "sendfile / zero-copy"
  - "整段 retention 删除"
prerequisites:
  - "Day 22 之前的 W4 primer"
  - "Day 09 WAL：顺序追加、fsync、恢复"
  - "Day 17 RDB/AOF：日志与快照的取舍"
  - "操作系统 page cache、mmap、sendfile 的基本概念"
estimated_minutes: 120
primary_language: "C++20"
secondary_language: "Rust"
---

# Day 22 · Kafka 日志：分段、稀疏索引与零拷贝

> **一句话结论**：Kafka 的快不是「把消息写进一个神奇的文件」，而是把**顺序追加、分段、稀疏索引、OS page cache、零拷贝**叠在一起：写入只碰 active segment 的尾部，读取先用索引定位到段内位置，再顺序扫描；删除只删整段，永远不原地改。

---

## 0. 本次问题

你有一个订单事件 topic，1 个 partition，峰值 20 万条/秒，保留 7 天：

- 消费者按 offset 拉取，为什么不用从文件头开始扫？
- 一个 partition 有几十 GB，为什么 broker 不把它们放进 JVM 堆？
- 消费者拉取 1MB 数据，为什么 Kafka 能做到接近网卡带宽？
- 磁盘满了，为什么删除旧数据不会产生随机写/碎片？
- broker 崩溃后，怎么知道最后一条有效消息在哪？

五个问题对应五个设计：

1. **分段**：一个 partition 不是一个大文件，而是一组按大小/时间滚动的 segment；
2. **稀疏索引**：不是每条消息都建索引，而是每隔 `index.interval.bytes` 记一个 offset → 物理位置；
3. **page cache**：broker 不把消息缓存在 JVM 堆，而是交给 OS 页缓存；
4. **零拷贝**：`sendfile` 把 page cache 直接送到 socket，省掉两次用户态拷贝；
5. **恢复/retention**：段尾截断 + 整段删除，避免随机写。

---

## 0.5 先建立直觉

### 一句话直觉

> **Kafka 的 partition 像一摞按时间装订的账本。**
>
> 新账只写最后一册的最后一页；每册有自己的起始行号（base offset）和一本薄薄的目录（稀疏索引）。你要查第 12345 行，先翻目录找到最近的页码，再往后翻几页；旧账本到期，整册搬走，不会从中间撕页。

### 生活类比

| Kafka 里的东西 | 生活里的东西 | 为什么像 |
|---|---|---|
| partition | 一摞账本 | 只有这一摞内保证顺序 |
| offset | 账本行号 | 单调递增，按行追加 |
| segment | 一册装订好的账本 | 写满就换下一册，旧册可整册归档 |
| base offset | 这一册的起始行号 | 文件名就是它 |
| sparse index | 每册的目录页 | 不标每一行，只标每隔一段 |
| active segment | 正在写的那一册 | 只有它在追加 |
| page cache | 书店手边最近翻过的册子 | OS 帮你缓存，不占 JVM 堆 |
| sendfile | 直接把册子递到窗口 | 不搬进你的工作台 |
| retention | 到期把整册下架 | 不撕单页，避免碎片 |
| log start offset | 现存最老一册的起始行号 | 更早的已经归档/删除 |
| HW / LEO | 已装订到哪 / 已写到哪 | 消费者只能读到已提交的部分 |

### 只需要记住三个词

1. **追加**：只写 active segment 尾部；顺序 I/O 远快于随机 I/O。
2. **索引**：稀疏索引 + 二分 + 顺序扫；索引小到可以 mmap，查找不碰 JVM 堆。
3. **零拷贝**：`sendfile` 省掉「page cache → 用户缓冲区 → socket」的 CPU 拷贝；磁盘 I/O 和 page cache 仍然存在。

### 第一遍可以先跳过

- Kafka Scala 的 `Log.append` 的 `LogAppendInfo`、`LogValidator`、压缩/事务分支；
- `OffsetIndex` 的 mmap 和相对 offset 编码；
- `sendfile` 在 TLS/压缩下的退化路径；
- 本文第 6 节的 C++ 实现和基准代码。

第一遍只读：**0.5、1、2、4、5**，能画出「partition → segments → index → fetch → sendfile」的图，并能解释「为什么删除只删整段」，就够了。

### 先和「一个文件 + B+ 树」对比

```text
方案 A：一个文件 + 每条消息建索引
  写入：随机位置？不，仍可追加，但索引要频繁更新
  读取：索引精确，但索引很大，内存/磁盘开销高
  删除：从中间删，产生空洞/碎片，需要 compaction

方案 B：一个文件 + 稀疏索引（Kafka）
  写入：只追加 active segment，顺序写
  读取：索引定位到段内近似位置，再顺序扫少量记录
  删除：整段删除，零碎片

方案 C：数据库表
  写入：B+ 树随机页；事务/WAL 开销
  读取：点查/范围查强，但吞吐/成本不同
  删除：行级删除 + purge，代价高
```

Kafka 选 B，是因为它的核心负载是「大量顺序追加 + 大量顺序读 + 按时间/大小整段淘汰」，而不是「随机点查/更新」。

---

## 1. 设计背景：约束从哪里来

### 1.1 消息队列的存储负载

Kafka 的 partition 负载有几个特点：

- **写多读多，但都是顺序的**：生产者追加，消费者从 offset 往后拉；
- **不更新历史**：消息一旦写入，不会原地改；
- **按时间/大小淘汰**：保留 7 天，而不是按行删除；
- **读可能落后很多**：消费者可以从头重放，也可以追最新；
- **吞吐优先**：单 broker 要跑几十万到上百万条/秒。

这些特点决定了：

- 追加日志比 B+ 树合适；
- 分段比一个大文件合适（删除/滚动/恢复都按段）；
- 稀疏索引比全量索引合适（索引小，查找仍然快）；
- page cache + sendfile 比 JVM 堆缓存合适（避免 GC 和大内存）。

### 1.2 为什么需要 segment

如果一个 partition 只有一个大文件：

- 删除旧数据要从文件中间删，产生空洞/碎片；
- 滚动/保留策略只能按字节截断，不灵活；
- broker 重启要扫描整个文件；
- 索引要覆盖整个文件，越来越大；
- 副本同步/迁移只能整文件传。

分段后：

- 只有 active segment 可写，其他段只读；
- 删除按段，整段 unlink，零碎片；
- 每段有自己的 base offset、索引、时间索引；
- 恢复只需扫描最后一段的尾部；
- 段可以按大小/时间滚动，保留策略按段的最大时间戳。

### 1.3 为什么索引是稀疏的

如果每条消息都记「offset → 文件位置」：

- 索引项 8 字节，1 亿条消息就是 800MB；
- 索引写入也是随机/频繁更新；
- 大多数查找其实只需要「跳到附近，再顺序扫几 KB」。

Kafka 选择每隔 `log.index.interval.bytes`（默认 4096 字节）记一项：

```text
offset 1000 -> position 0
offset 1050 -> position 4096
offset 1102 -> position 8192
...
```

查找 offset=1075：

1. 二分索引，找到 1050 -> 4096；
2. 从 4096 开始顺序扫，直到 1075 或超过；
3. 最多扫约 4KB 的消息，成本很低。

索引项只存「相对 base offset（4B）+ 物理位置（4B）」，所以一个段几百万条消息，索引也只有几 MB，可以 mmap。

### 1.4 为什么用 page cache

Kafka 不把消息放在 JVM 堆：

- JVM 堆大 -> GC 停顿；堆小 -> 缓存不住；
- OS page cache 由内核管理，读写文件自动缓存；
- 生产者写入 page cache 就算「写成功」（取决于 flush 配置），消费者读取可能直接命中 page cache；
- broker 重启，page cache 可能还在（只要机器没重启）。

代价：

- page cache 不是「Kafka 的缓存」，无法精确控制淘汰；
- 机器内存被其他进程抢，Kafka 读会回磁盘；
- `fsync` 仍然要等磁盘，Kafka 默认不每条 fsync，而是依赖副本 + 刷盘策略。

### 1.5 为什么需要零拷贝

传统「读文件 → 发 socket」：

```text
磁盘 --DMA--> page cache --CPU copy--> 用户缓冲区 --CPU copy--> socket buffer --DMA--> 网卡
```

两次 CPU 拷贝 + 四次上下文切换（read/write 各一次）。

`sendfile`：

```text
磁盘 --DMA--> page cache --scatter/gather--> socket buffer --DMA--> 网卡
```

数据不再进用户态；CPU 只处理描述符/长度。对 Kafka 这种「读出去不需要修改」的场景，收益很大。

但注意：

- `sendfile` 不省磁盘 I/O，也不省 page cache；
- TLS/压缩/需要修改数据时，不能直接用 sendfile，可能退化为用户态拷贝；
- 零拷贝是「减少 CPU 拷贝」，不是「完全零复制」。

### 1.6 关键约束

| 约束 | 具体表现 | 对设计的影响 |
|---|---|---|
| 吞吐 | 单 broker 几十万~百万条/秒 | 顺序追加、批量、page cache |
| 延迟 | 生产/消费 p99 要低 | 不每条 fsync；零拷贝；稀疏索引 |
| 存储 | 保留 7 天，几十 TB | 分段 + 整段 retention |
| 顺序 | 同 partition 内有序 | 单 active segment 追加 |
| 恢复 | broker 崩溃后快速重启 | 只扫最后一段 + 索引重建 |
| 读放大 | 消费者可能从头重放 | 分段 + 索引 + 顺序读 |
| 内存 | JVM 堆不能太大 | page cache 放 OS |

### 1.7 三个真实失败模式

**失败模式 1：把 segment 设得太大。**

`log.segment.bytes=10GB`，一个段写满要很久；retention 只能按整段删，导致「该删的删不掉、磁盘突然满」。段大小要匹配保留窗口和磁盘。

**失败模式 2：索引损坏/丢失。**

broker 崩溃后索引文件可能损坏。Kafka 会重建索引（扫描段），但如果段本身损坏/截断，恢复会截断到最后一个有效 batch。索引不是 source of truth，日志才是。

**失败模式 3：以为零拷贝=不占内存。**

page cache 仍然占内存；消费者读得慢，page cache 可能被脏页/其他进程挤掉；`sendfile` 也可能因为 TLS 退化。零拷贝只减少 CPU 拷贝，不消除 I/O。

---

## 2. 架构与数据流

### 2.1 partition 的目录结构

```text
topic-orders-0/
├── 00000000000000000000.log       # base offset 0
├── 00000000000000000000.index     # offset -> position
├── 00000000000000000000.timeindex # timestamp -> offset
├── 00000000000000001000.log       # base offset 1000
├── 00000000000000001000.index
├── 00000000000000001000.timeindex
└── leader-epoch-checkpoint
```

段文件名用 20 位零填充的 base offset；`.log` 是记录，`.index` 是稀疏 offset 索引，`.timeindex` 是时间索引。

### 2.2 写入路径

```mermaid
flowchart TD
    P[Producer batch] --> L[Log.append]
    L --> A{active segment<br/>还有空间?}
    A -->|是| S[LogSegment.append]
    A -->|否| R[roll: 新 segment]
    R --> S
    S --> F[FileRecords.append<br/>顺序写]
    F --> PC[(OS page cache)]
    PC -.按 flush 策略.-> D[(Disk)]
    S --> I[OffsetIndex.append<br/>每 4KB 一项]
```

### 2.3 读取路径

```mermaid
flowchart TD
    C[Consumer fetch offset=1075] --> L[Log.read]
    L --> S[定位 segment<br/>base <= 1075 < next]
    S --> I[OffsetIndex.lookup 1075]
    I --> P[得到 <=1075 的最近 position]
    P --> SCAN[从 position 顺序扫描]
    SCAN --> R[返回 records]
    R --> Z[FileRecords.writeTo / sendfile]
    Z --> N[Socket]
```

### 2.4 段滚动与 retention

```mermaid
stateDiagram-v2
    [*] --> Active
    Active --> Active: append
    Active --> Sealed: 达到 segment.bytes / segment.ms
    Sealed --> Sealed: 只读、可被消费
    Sealed --> Deleted: 超过 retention.bytes / retention.ms
    Active --> Sealed: broker 关闭/强制 roll
```

### 2.5 关键对象

| 对象 | 职责 | 生命周期 |
|---|---|---|
| `Log` | 一个 partition 的段列表、next offset、roll/retention | partition 生命周期 |
| `LogSegment` | 一个段的记录、索引、字节数 | 段生命周期 |
| `OffsetIndex` | 稀疏 offset → position | 段生命周期 |
| `TimeIndex` | timestamp → offset | 段生命周期 |
| `FileRecords` | 段文件的读写抽象 | 段生命周期 |
| `LogAppendInfo` | 本次 append 的 offset 范围/时间 | 一次 append |
| `LogOffsetMetadata` | offset + segment + position | 一次 fetch |
| `HW/LEO` | 已提交高水位 / 日志末端 | partition 生命周期 |

### 2.6 五条不变量

1. **同一 partition 的 offset 严格递增。** 新记录 offset = next_offset。
2. **segment 内记录按 offset 有序。** 追加天然满足，恢复后要校验。
3. **索引项只指向真实记录。** 索引损坏可以重建，不能作为 source of truth。
4. **删除只删整段。** active segment 不删；retention 先 roll 再删。
5. **消费者只能读到 HW 之前的消息。** leader 的 LEO 可能更大。

---

## 3. 源码关键路径（Kafka 3.x）

> 只追一条线：**append 怎么滚动 → index 怎么稀疏 → fetch 怎么定位 → sendfile 怎么发**。不逐行读 Scala。

### 3.1 `Log.append`

`Log.append` 的职责：

1. 校验 record batch；
2. 找到/创建 active segment；
3. 如果 active segment 满了/到期，roll；
4. 调用 `LogSegment.append` 写入；
5. 更新 `nextOffsetMetadata`、`logEndOffset`；
6. 可能触发 flush/retention。

简化：

```scala
def append(records: MemoryRecords, ...): LogAppendInfo = {
  val segment = maybeRoll(records.sizeInBytes(), ...)
  val appendInfo = segment.append(records, ...)
  nextOffsetMetadata = new LogOffsetMetadata(appendInfo.lastOffset + 1, ...)
  ...
}
```

`maybeRoll` 的判断包括：

- `segment.bytes`：再加这批会超过段大小；
- `segment.ms`：段最老消息超过时间；
- `index.bytes`：索引文件满；
- 事务/压缩等边界。

### 3.2 `LogSegment.append`

`LogSegment.append` 是真正的文件写入：

```scala
def append(records: MemoryRecords, ...): LogAppendInfo = {
  val physicalPosition = log.sizeInBytes()
  val appended = log.append(records)
  // 更新 offset index：每 indexIntervalBytes 记一项
  if (bytesSinceLastIndexEntry > indexIntervalBytes) {
    offsetIndex.append(lastOffset, physicalPosition)
    timeIndex.maybeAppend(maxTimestampSoFar, offsetOfMaxTimestamp)
    bytesSinceLastIndexEntry = 0
  }
  ...
}
```

关键点：

- `physicalPosition` 是记录在 `.log` 文件里的字节位置；
- 索引写入是**稀疏**的，不是每条；
- `timeIndex` 只在最大时间戳变化时追加；
- 写入是顺序 append，不需要 seek 到中间。

### 3.3 `OffsetIndex`

`OffsetIndex` 是 mmap 的定长数组：

```scala
class OffsetIndex(file: File, baseOffset: Long, maxIndexSize: Int) {
  private var mmap: MappedByteBuffer = ...
  def append(offset: Long, position: Int): Unit = {
    require(offset > lastOffset)
    mmap.putInt((offset - baseOffset).toInt)  // 相对 offset，4B
    mmap.putInt(position)                    // 物理位置，4B
  }
  def lookup(targetOffset: Long): OffsetPosition = {
    // 二分找到 <= target 的最后一个 entry
  }
}
```

为什么是相对 offset？

- 绝对 offset 是 8B，相对 offset 通常 4B；
- 一个段内 offset 跨度有限，4B 足够；
- 索引更小，mmap 更省内存。

### 3.4 `Log.read` / `fetch`

消费者 fetch 时：

1. 根据 fetch offset 找到 segment（段 base <= offset < next）；
2. `OffsetIndex.lookup(offset)` 得到最近的 `(offset, position)`；
3. 从 `position` 开始顺序扫，直到凑够 `maxBytes` 或到达 next；
4. 返回 `FileRecords`（文件切片），而不是把数据复制到 JVM 堆。

这一步是「索引 + 顺序扫」的组合：索引只负责跳到附近，真正的记录解析仍是顺序的。

### 3.5 `FileRecords.writeTo` / sendfile

Kafka 发给消费者时，如果记录还在文件里、不需要变换，会走：

```java
public long writeTo(GatheringByteChannel channel, long position, int length) {
    return channel.write(buffer); // 或 FileChannel.transferTo
}
```

`TransferableRecords` 的 `writeTo` 在支持时调用 `FileChannel.transferTo`，Linux 下就是 `sendfile`：

```text
page cache --scatter/gather--> socket --DMA--> NIC
```

不经过 JVM 堆，也不经过用户态缓冲区。对 TLS/压缩等需要改写的场景，可能退化。

### 3.6 恢复：`LogSegment.recover`

broker 崩溃后：

1. 扫描最后一段的 `.log`，逐 batch 校验；
2. 找到最后一个完整 batch 的结尾；
3. 截断后面的半条/损坏 batch；
4. 重建 offset/time index；
5. 更新 `logEndOffset`。

索引不是 source of truth：它可以重建，日志才是。恢复的目标是「找到最后一个完整 batch」，不是「相信索引文件」。

### 3.7 retention：整段删除

`Log.deleteOldSegments` 会：

- 按 `retention.ms` 找最老段的最大时间戳；
- 按 `retention.bytes` 算总大小；
- 只删除 **非 active** 的整段；
- 如果 active 段本身超过 retention，先 roll，再删。

这避免了「从文件中间删消息」的随机写和碎片。

### 3.8 配置地图

| 配置 | 默认 | 作用 | 调大的代价 |
|---|---|---|---|
| `log.segment.bytes` | `1GB` | 单段最大字节 | 段太大，retention 粒度粗 |
| `log.roll.ms` / `log.roll.hours` | 7 天 | 按时间滚动 | 段可能很大 |
| `log.index.interval.bytes` | `4096` | 稀疏索引间隔 | 索引更小，扫描更多 |
| `log.index.size.max.bytes` | `10MB` | 单段索引上限 | 索引更大 |
| `log.retention.bytes` | `-1` | 按大小保留 | 磁盘占用 |
| `log.retention.ms` / `hours` | 7 天 | 按时间保留 | 磁盘占用 |
| `log.retention.check.interval.ms` | `5min` | 检查频率 | 删除延迟 |
| `log.flush.interval.messages` | 无 | 每 N 条 fsync | 持久性 vs 延迟 |
| `log.flush.interval.ms` | 无 | 每 N ms fsync | 持久性 vs 延迟 |

Kafka 默认不每条 fsync，而是依赖 page cache + 副本；这是吞吐和持久性的取舍。

### 3.9 语言对照

- **RocketMQ**：CommitLog 是所有队列共享的追加日志，ConsumeQueue 是轻量索引；和 Kafka 的 partition log 类似，但组织方式不同（Day 25）。
- **Pulsar**：BookKeeper ledger 分段存储，存算分离；segment 是 BookKeeper 的 ledger（Day 26）。
- **LevelDB/RocksDB**：SST 也是有序文件，但面向点查/范围查，不面向「按 offset 顺序消费」。
- **C++**：Kafka 的 C++ 客户端 `librdkafka` 只负责协议/网络；broker 存储仍是 JVM。
- **Rust**：`rskafka` 等客户端；broker 实现如 Redpanda 用 C++ 复刻了类似的分段日志。

---

## 4. 关键设计技巧

### 技巧 1：追加 + 分段，而不是一个文件

- **做法**：partition 由多个 segment 组成，只有最后一个 active 可写；写满/到期就 roll。
- **为什么有效**：顺序写；删除/归档按段；恢复只扫最后一段；索引按段独立。
- **代价**：段大小/滚动策略要调；段太多影响打开文件数；段太大影响 retention 粒度。
- **适用边界**：日志、事件流、消息队列。随机更新多的场景不适合。

### 技巧 2：稀疏索引 + 二分 + 顺序扫

- **做法**：每 `index.interval.bytes` 记一个 `(offset, position)`；查找先二分，再扫最多几 KB。
- **为什么有效**：索引小到可 mmap；查找不需要全段扫描；顺序扫对 page cache 友好。
- **代价**：查找不能精确定位，必须扫少量记录；索引间隔越小索引越大。
- **适用边界**：按 offset 顺序读；点查/随机跳转少。

### 技巧 3：page cache 而不是 JVM 堆

- **做法**：消息留在文件/page cache；broker 只保留少量元数据。
- **为什么有效**：避免 GC；OS 可以缓存大量数据；读写都走 page cache。
- **代价**：内存不可精确控制；page cache 被挤掉会回磁盘；fsync 仍然慢。
- **适用边界**：大容量、顺序读写；不能接受 OS 缓存行为不可控的场景要另选。

### 技巧 4：sendfile 零拷贝

- **做法**：`FileChannel.transferTo` 把 page cache 直接送到 socket，不经过用户态。
- **为什么有效**：省两次 CPU 拷贝；适合大量「原样发送文件」的场景。
- **代价**：TLS/压缩/改写会退化；不省磁盘 I/O；小消息收益有限。
- **适用边界**：大 batch、原始日志传输；需要加密/转换的链路要评估。

### 技巧 5：整段 retention，而不是逐条删除

- **做法**：按时间/大小找最老段，整段 unlink；active 段不删。
- **为什么有效**：零碎片、O(1) 删除、顺序 I/O；不需要 tombstone/compaction。
- **代价**：删除粒度粗；段大小影响保留精度；不能按 key 删除。
- **适用边界**：按时间/大小保留的日志。需要 key 级删除用 compaction（另讲）。

### 技巧 6：恢复只信日志，不信索引

- **做法**：崩溃后扫描最后一段，校验 batch，截断坏尾，重建索引。
- **为什么有效**：索引是派生数据，可能损坏/落后；日志才是事实。
- **代价**：恢复要扫描；大段恢复慢；需要 clean shutdown marker 优化。
- **适用边界**：所有「日志 + 派生索引」系统。

---

## 5. 反例与边界

| 看起来对的用法 | 实际问题 | 正确做法 |
|---|---|---|
| 一个 partition 一个大文件 | 删除/恢复/索引都难，碎片多 | 分段 + 整段删除 |
| 每条消息都建索引 | 索引膨胀，写入放大 | 稀疏索引 + 扫描 |
| 把消息缓存在 JVM 堆 | GC 停顿，堆外内存浪费 | page cache + 小堆 |
| 认为零拷贝=不占内存 | page cache 仍占内存 | 监控 page cache/磁盘 I/O |
| 每条消息 fsync | 吞吐骤降 | 依赖副本 + 批量/定时 flush |
| retention 逐条删 | 随机写/碎片/慢 | 整段删除；需要 key 删除用 compaction |
| 段设成 10GB | retention 粒度粗，磁盘突然满 | 按保留窗口/磁盘规划段大小 |
| 索引损坏就丢数据 | 索引可重建 | 从 `.log` 恢复并重建索引 |
| 消费者能读到 LEO | 只能读到 HW | 理解 leader/follower 的 HW |
| 把 Kafka 当日志数据库 | 不支持随机更新/复杂查询 | 用 DB/OLAP；Kafka 只做流 |

### 压力下会发生什么

- **写入打满**：active segment 快速滚动；index 写入频繁但仍是顺序 mmap；page cache 变脏，flush 跟不上会影响读。
- **消费者落后**：从老 segment 读，page cache 不命中，回磁盘；retention 可能在你读完前删掉段（`OffsetOutOfRange`）。
- **磁盘满**：retention 检查间隔内可能写满；需要磁盘告警、配额、提前 roll/delete。
- **broker 崩溃**：最后一段可能半写；恢复扫描/截断；索引重建；clean shutdown 可加速。
- **零拷贝退化**：TLS/压缩/代理层导致数据进用户态；CPU 拷贝回来，吞吐下降。
- **段太多**：打开文件句柄、索引 mmap 增多；需要控制段大小/数量。
- **副本同步**：follower 落后，HW 不前进，消费者读不到最新；LEO 与 HW 的差是可见性边界。

---

## 6. 最小实现（C++20）

> 目标：把「分段日志 + 稀疏索引 + 按 offset 读 + 截断恢复 + 整段 retention + 零拷贝计数」做成能跑、能测、能破坏的小系统。不是 Kafka broker，但每条不变量都有测试。

### 6.1 文件与结构

```text
day-022-kafka-log/
├── README.md
└── code/
    ├── CMakeLists.txt
    ├── main.cpp                  # 命令行入口
    ├── demo.cpp                  # 分段/索引/retention/零拷贝演示
    ├── bench.cpp                 # append/read/index/transfer 基准
    ├── src/
    │   ├── common.hpp            # Offset / Record / record_size
    │   ├── offset_index.hpp/.cpp # 稀疏索引 + 二分 floor
    │   ├── log_segment.hpp/.cpp  # 单段：追加/读/截断/重建索引
    │   ├── log.hpp/.cpp          # 多段：滚动/retention/跨段读
    │   └── transfer.hpp/.cpp     # buffered vs zero-copy 计数模型
    └── tests/
        ├── test_support.hpp/.cpp
        ├── test_registry.cpp     # 14 个用例
        └── tests_log.cpp         # offset/分段/索引/读/截断/retention
```

职责边界：`OffsetIndex` 只管 `(offset, position)`；`LogSegment` 只管一个段；`Log` 只管多段和滚动/保留；`transfer` 只做计数模型。所有文件低于 600 行（最大 `tests_log.cpp` 169 行）。

### 6.2 稀疏索引

```cpp
bool OffsetIndex::append(Offset offset, u64 position) {
    if (!entries_.empty()) {
        const IndexEntry& last = entries_.back();
        if (offset <= last.offset) return false;
        if (position - last.position < interval_bytes_) return false;
    }
    entries_.push_back(IndexEntry{offset, position});
    return true;
}

std::optional<IndexEntry> OffsetIndex::lookup(Offset target) const {
    auto it = std::upper_bound(entries_.begin(), entries_.end(), target,
        [](Offset value, const IndexEntry& entry) { return value < entry.offset; });
    if (it == entries_.begin()) return std::nullopt;
    return *std::prev(it);
}
```

### 6.3 段追加

```cpp
Offset LogSegment::append(Record record) {
    const u64 position = bytes_;
    record.offset = next_offset_++;
    bytes_ += record_size(record);
    records_.push_back(std::move(record));
    (void)index_.append(records_.back().offset, position);
    return records_.back().offset;
}
```

索引是「尝试追加」：只有达到 `index_interval_bytes` 才真正记一项。

### 6.4 多段滚动与 retention

```cpp
Offset Log::append(std::string key, std::string value, std::int64_t ts) {
    Record record{next_offset_, std::move(key), std::move(value), ts};
    const u64 size = record_size(record);

    if (!segments_.empty() && !segments_.back()->empty() &&
        segments_.back()->byte_size() + size > config_.segment_max_bytes) {
        roll();
    }

    const Offset offset = active().append(std::move(record));
    next_offset_ = offset + 1;
    total_bytes_ += size;
    enforce_retention();
    return offset;
}
```

`enforce_retention` 只删最老的整段，active 段永远保留。

### 6.5 零拷贝计数

```cpp
struct TransferStats {
    u64 bytes;
    u64 cpu_data_copies;
    u64 dma_copies;
    u64 syscalls;
};

TransferStats buffered_send(u64 bytes) { return {bytes, 2, 2, 2}; }
TransferStats zero_copy_send(u64 bytes) { return {bytes, 0, 2, 1}; }
```

这不是实际 I/O，只是把两种路径的拷贝/系统调用次数显式化，方便测试和文章对比。

### 6.6 运行

```bash
cd step1/week-04-messaging/day-022-kafka-log/code
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

其他入口：

```bash
./build/kafka_log_demo --demo
./build/kafka_log_demo --bench
./build/kafka_log_demo --list
./build/kafka_log_demo --case index_lookup
```

### 6.7 预期输出（节选）

```text
== 1. 分段日志 ==
  next_offset=12，segments=2，bytes=380
  segment [6, 9) records=3 bytes=189
  segment [9, 12) records=3 bytes=191

== 2. 稀疏索引 ==
  interval=32B，记录 2 个索引项：(0->0) (2->40)
  查找 offset=2 先二分到最近的索引项，再向后扫。

== 3. 按 offset 读 ==
  offset=6 key=order-6
  offset=7 key=order-7
  offset=8 key=order-8

== 4. retention ==
  log_start_offset=6（最老的段已被整段删除）

== 5. 零拷贝计数 ==
  1MB: buffered cpu_copies=2 syscalls=2；sendfile cpu_copies=0 syscalls=1
```

### 6.8 14 个用例

| 组 | 用例 | 验证的不变量 |
|---|---|---|
| offset | `append_offsets` | 同 partition offset 严格递增 |
| 分段 | `segment_roll` | 超段大小滚动，base/next 连续 |
| 索引 | `index_sparse` | 只按间隔记录，不是每条 |
| 索引 | `index_lookup` | 二分 floor；越界行为 |
| 索引 | `index_large` | 1 万项二分查找 |
| 读 | `read_basic` | 从 offset 读、key/value 保持 |
| 读 | `read_across_segments` | 跨段读，offset 连续 |
| 读 | `read_limits` | max_records / max_bytes |
| 截断 | `truncate` | 截断后 next_offset 回退、可复用 |
| 保留 | `retention` | 只删整段，总字节受限 |
| 边界 | `empty_log` | 空日志的 start/next/read |
| 零拷贝 | `zero_copy` | 0 次 CPU 数据拷贝、1 次 syscall |
| 拷贝 | `buffered_copy` | 传统路径 2 次 CPU 拷贝 |
| 统计 | `segment_info` | 段记录/字节总和一致 |

### 6.9 基准（本机实测）

环境：Windows 11 + MinGW-w64 g++ 15.2，Release（`-O2`），单线程。

| 实验 | 结果 |
|---|---|
| 10 万条 append | 9.5ms；87 段；5.69MB |
| offset=50000 读 10000 条 | 1.35ms |
| 100 万次稀疏索引 lookup | 8.1ms；1000 项 |
| 5.69MB 零拷贝计数 | cpu_data_copies=0，syscalls=1 |

数字只说明量级；真实 Kafka 还要加上网络、压缩、副本同步和磁盘 I/O。

### 6.10 三个实现坑

1. **`max_bytes` 判断把当前记录算了两遍。** 第一版写成了 `record_size + size > max_bytes`，导致明明能放一条却提前退出；改成 `used + size` 后才正确。
2. **retention 把 active segment 删了。** 如果只按总字节删，最后可能把正在写的段也删掉；必须保留至少一个 active 段，且删除前先 roll。
3. **索引在截断后没有重建。** `truncate_to` 只删记录、不重建索引，后续 `lookup` 会指向不存在的记录；必须 `clear + rebuild`。

### 6.11 生产化缺口

这个实现刻意省略了：

1. **真实文件 I/O**：用内存 `vector<Record>`，没有 mmap/文件句柄/page cache；
2. **RecordBatch 格式**：没有 CRC、压缩、事务标记、控制 batch；
3. **时间索引**：只有 offset 索引；
4. **副本/HW/LEO**：没有 follower、ISR、HW 推进；
5. **日志清理/compaction**：只有 retention，没有 key 级 compaction；
6. **恢复**：没有半写 batch 检测、clean shutdown marker；
7. **并发**：单线程，没有多生产者/消费者竞态；
8. **零拷贝真实实现**：只有计数模型，没有 `sendfile`；
9. **监控**：没有 segment 数、索引大小、HW lag、磁盘用量；
10. **安全/配额**：没有 ACL、磁盘配额、限流。

这些缺口不影响本课的核心不变量，但在生产环境里，每一个都可能变成事故。

---

## 7. 如何借鉴到自己的项目

### 7.1 可以复用的模式

- **追加日志 + 分段**：事件流、审计、WAL、消息队列。
- **稀疏索引 + 二分 + 顺序扫**：大文件按 key/offset 查找。
- **page cache 优先**：大块顺序读写，不把数据搬进应用堆。
- **sendfile 零拷贝**：原样发送文件/大块数据。
- **整段 retention**：按时间/大小淘汰，避免逐条删除。
- **日志为 source of truth，索引可重建**：恢复时先校验日志。

### 7.2 接口清单

```text
[ ] 写入是否只追加 active segment？是否有 roll 策略？
[ ] segment 大小是否匹配 retention/磁盘/恢复时间？
[ ] 索引是否稀疏？查找是否二分 + 有限扫描？
[ ] 索引损坏能否从日志重建？
[ ] 删除是否整段？active 段是否受保护？
[ ] 读取是否走 page cache/零拷贝？TLS/压缩会不会退化？
[ ] 是否区分 LEO 与 HW？消费者能读到哪？
[ ] 崩溃恢复是否只扫最后一段？半写 batch 如何处理？
[ ] 是否有 segment 数、索引大小、磁盘用量、HW lag 指标？
[ ] 是否有磁盘满/段过大/索引损坏的演练？
```

### 7.3 迁移步骤

1. **先做 append-only + offset**：保证顺序和幂等写入。
2. **分段**：按大小/时间滚动；先不做复杂 retention。
3. **稀疏索引**：先全量索引，再改成每 N 字节一项；测量查找/内存。
4. **读取路径**：索引定位 + 顺序扫；加 max_bytes/max_records。
5. **retention**：整段删除；保护 active 段。
6. **恢复**：扫最后一段、截断坏尾、重建索引。
7. **零拷贝**：先测量 CPU 拷贝占比，再决定是否用 sendfile；注意 TLS/压缩。

### 7.4 决策表

| 场景 | 建议 | 理由 |
|---|---|---|
| 事件流/消息队列 | 分段追加日志 + offset | 顺序写、可重放、整段淘汰 |
| 随机点查/更新 | B+ 树/DB | 追加日志不擅长随机更新 |
| 大文件原样传输 | sendfile/零拷贝 | 省 CPU 拷贝 |
| 需要 TLS/压缩 | 评估零拷贝退化 | 可能回用户态 |
| 保留 7 天 | segment + retention | 整段删除，零碎片 |
| 需要按 key 删除 | compaction | retention 不够 |
| 需要强一致读 | 等 HW/ISR + acks | Day 23/24 |

---

## 8. 练习

**基础**

1. 把 `segment_max_bytes` 改成 64B，观察段数量和索引项变化。
2. 把 `index_interval_bytes` 改成 1，比较索引大小和查找成本。
3. 给 `Log` 加 `segment_ms`，按时间滚动。

**进阶**

1. 实现时间索引：`timestamp -> offset`，支持按时间查找。
2. 实现半写 batch 检测：最后一个 batch 不完整时截断并重建索引。
3. 实现真实文件 `FileRecords` + `mmap` 索引，比较内存版和文件版。
4. 实现 `sendfile` 的 C++ 版本（Linux `sendfile(2)`），测量 CPU 拷贝。

**挑战**

1. 设计一个 1 亿条/天、保留 7 天、3 副本的 partition 存储方案：segment 大小、索引间隔、磁盘、恢复时间。
2. 比较 Kafka segment、RocksDB SST、Redis AOF 的追加/索引/删除策略。
3. 写一页设计说明：如果要把「按 offset 读」改成「按 key 查」，需要加什么索引？代价是什么？

---

## 9. 自测题

<details>
<summary>点击展开答案</summary>

1. **问题**：为什么 Kafka 的 partition 要分段，而不是一个大文件？
   **答案**：分段让写入只追加 active 段；删除按整段，零碎片；恢复只扫最后一段；索引按段独立，便于 mmap；retention 按段的时间/大小执行。

2. **问题**：稀疏索引如何找到 offset=1075 的记录？
   **答案**：二分索引找到不大于 1075 的最近索引项（如 1050 -> position 4096），从 position 4096 开始顺序扫描，直到 1075 或超过。最多扫约 index.interval.bytes 的数据。

3. **问题**：为什么 Kafka 不把消息放在 JVM 堆？
   **答案**：JVM 堆大导致 GC 停顿，堆小缓存不住；OS page cache 可以缓存大量文件页，读写都走内核，broker 只保留元数据。代价是内存不可精确控制、fsync 仍然慢。

4. **问题**：`sendfile` 省掉了哪几次拷贝？它省磁盘 I/O 吗？
   **答案**：省掉 page cache → 用户缓冲区、用户缓冲区 → socket 两次 CPU 数据拷贝；仍有磁盘→page cache、socket→NIC 的 DMA。它不省磁盘 I/O，也不省 page cache。

5. **问题**：为什么删除旧数据只删整段？
   **答案**：整段 unlink 是 O(1)、无碎片、顺序 I/O；逐条删除会产生随机写/空洞，还要更新索引。active 段不能删，retention 前先 roll。

6. **问题**：broker 崩溃后，索引损坏了怎么办？
   **答案**：索引是派生数据，从 `.log` 扫描最后一段、校验 batch、截断坏尾，再重建 offset/time index。日志是 source of truth。

7. **问题**：消费者能读到 LEO 吗？
   **答案**：不能。消费者只能读到 HW（high watermark），即所有 ISR 都复制到的位置；LEO 是 leader 日志末端，可能更大。HW 之后的消息对消费者不可见。

8. **问题**：零拷贝在什么情况下会退化？
   **答案**：需要 TLS 加密、压缩、修改数据、代理转发等场景，数据必须进入用户态处理，`sendfile` 可能退化为普通 read/write，CPU 拷贝回来。

</details>

---

## 10. 模式卡片

```text
模式名称：分段追加日志 + 稀疏索引
解决什么问题：大容量消息/事件按 offset 顺序写、顺序读、按时间淘汰。
核心机制：active segment 追加；写满/到期 roll；每 N 字节记一个 offset->position；
          查找二分索引后顺序扫；删除整段。
代价/限制：段大小/索引间隔要调；随机点查弱；删除粒度粗；恢复要扫段。
不适用场景：随机更新、按 key 删除、复杂查询；这些用 B+ 树/DB/compaction。
一个最小例子：offset 1075 -> 索引 1050@4096 -> 扫到 1075；retention 删整段。
```

```text
模式名称：page cache + sendfile 零拷贝
解决什么问题：大块顺序读的 CPU 拷贝和 JVM 堆压力。
核心机制：消息留在文件/page cache；sendfile 把 page cache 直接送到 socket；
          broker 只保留元数据，不把数据搬进堆。
代价/限制：page cache 不可精确控制；TLS/压缩会退化；不省磁盘 I/O。
不适用场景：需要加密/改写/复杂处理的数据；小消息收益有限。
一个最小例子：1MB 文件 -> sendfile：0 次 CPU 数据拷贝、1 次 syscall；
          传统 read+write：2 次 CPU 拷贝、2 次 syscall。
```

---

## 11. 下次预习

- **Day 23 · Kafka Producer：批量、重试与幂等**。
- 带着三个问题读：
  1. `RecordAccumulator` 为什么按 partition 攒批？批次什么时候发送？
  2. `acks=all` + `max.in.flight` 如何影响顺序和重复？
  3. PID + sequence 如何让 broker 去重？幂等生产者能跨会话吗？
- 回看本文的 2.2 和 3.5：producer 的 batch 最终变成 broker 的 append；零拷贝只负责「读出去」，不负责「写进来」。

---

## 参考资料

- Kafka 官方文档：[Log](https://kafka.apache.org/documentation/#log)、[Design](https://kafka.apache.org/documentation/#design)、[Configuration](https://kafka.apache.org/documentation/#configuration)（访问日期 2026-12-02）。
- Kafka 源码：`core/src/main/scala/kafka/log/Log.scala`、`LogSegment.scala`、`OffsetIndex.scala`；`clients/src/main/java/org/apache/kafka/common/record/FileRecords.java`、`TransferableRecords.java`（访问日期 2026-12-02）。
- Kafka 源码：[Log.scala](https://github.com/apache/kafka/blob/trunk/core/src/main/scala/kafka/log/Log.scala)、[LogSegment.scala](https://github.com/apache/kafka/blob/trunk/core/src/main/scala/kafka/log/LogSegment.scala)、[OffsetIndex.scala](https://github.com/apache/kafka/blob/trunk/core/src/main/scala/kafka/log/OffsetIndex.scala)。
- `sendfile(2)` man page：<https://man7.org/linux/man-pages/man2/sendfile.2.html>。
- 本仓库：[W4 primer](../00-primer.md)、[Day 09 WAL](../../week-02-storage/day-009-wal-group-commit/README.md)、[Day 17 RDB/AOF](../../week-03-redis/day-017-rdb-aof/README.md)。
- 本课代码：[src/](code/src/)、[tests/](code/tests/)、[main.cpp](code/main.cpp)、[CMakeLists.txt](code/CMakeLists.txt)。
