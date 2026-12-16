# ArchDesign

| 路线 | 学习内容 | 节奏 | 入口 |
|---|---|---|---|
| Step 1 | 架构与基础设施的通用机制 | 每两天 19:00 | [路线图](ROADMAP.md) |
| Step 2 | 研读 8 个中间件与网络库项目 | 每天 19:00 | [学习说明](step2/README.md) · [路线图](step2/ROADMAP.md) |

两个时间均使用 Asia/Shanghai。课号和进度按各自的路线图记录。

## Step 1 · 架构基础与机制训练

> 用约 120 天，拆解主流中间件与基础设施中真正可迁移的设计。
>
> 目标不是“读完 60 次课”，而是留下 **48 张设计模式卡片 + 8 次复盘 + 4 个阶段工作坊**。

Step 1 是面向已有工程经验开发者的**隔日训练计划**。每两天推进一个单元，选一个真实系统的一个子模块，回答四个问题：

1. 它当年到底遇到了什么约束，才长成这个样子？
2. 它的数据流、状态机和关键路径是什么？
3. 哪几个实现技巧是“换了语言仍然成立”的？
4. 我自己的项目里，应该在什么边界内借鉴，什么时候不该借鉴？

---

## 1. 课程规模

- **周期**：60 次学习单元，**每两天一次，约 120 天**。
- **结构**：4 个阶段 ×（14 个核心单元 + 1 个阶段工作坊）= 60 次。
- **核心**：48 个主题深挖 + 8 次周复盘；另加 4 个阶段工作坊。
- **节奏**：每两天 **19:00（Asia/Shanghai）** 推进下一次；留出一天消化、补代码和读源码。
- **当前进度**：Day 01–29 与 **工作坊 A（存储引擎压测与崩溃恢复）** 已交付。下一课是 **Day 30 · Raft 读、快照与成员变更**（W5 · 协调专题，[primer](step1/week-05-coordination/00-primer.md) 已就绪）。下一次为 **2026-12-18 19:00**，之后保持每 48 小时。
- **每次投入**：建议 90–120 分钟。
  - 45 分钟：读文章、画数据流；
  - 30 分钟：读指定源码/文档并做笔记；
  - 30 分钟：运行/修改代码，做一次破坏性实验；
  - 15 分钟：写一张模式卡片，更新进度。
- **最低完成线**（只有 45 分钟时）：读“背景 + 架构 + 技巧”，运行示例，回答自测题；代码练习留到下一个单元前。
- **不绑定日历日期**：按“单元”推进，断档后从下一个未完成单元继续，不需要补日期。

### 1.1 技术栈与取材偏好

根据你的背景（**C++ > Rust > Java**），后续课程按下面的原则取材：

- **代码默认 C++20**；Rust 作为第二实现/特定主题对照；不强制每课双语言。
- **Java 只在它是事实标准或最佳教学样本时出现**：`ThreadPoolExecutor`、Netty、Kafka、Log4j2 等；重点追机制，不要求通读整个仓库。
- **每个主题尽量给 C++/Rust 生态的对应物**；如果 C++/Rust 有更贴近生产、更适合你复用的实现，优先用它作为主线。
- **不以语言偏好牺牲案例质量**：Java 官方实现仍然是重要参考，但会明确标注“这是 Java 参考实现，练习用 C++/Rust 重写”。
- 代码示例默认跨平台；涉及 `epoll`、`io_uring`、`fork` 等 Linux 特性时会明确标注。

| 主题 | 主案例（可能是 Java/C/Go） | C++/Rust 对照 |
|---|---|---|
| 线程池/执行器 | OpenJDK `ThreadPoolExecutor` | Folly Executor、Boost.Asio、Taskflow、Rust Rayon |
| 事件循环 | Redis `ae`、Netty | Seastar、Boost.Asio、libuv（C）、Rust mio/Tokio |
| 定时器 | Netty `HashedWheelTimer`、Kafka `TimingWheel` | C++ 时间轮实现、Rust `tokio::time` |
| 异步日志 | Log4j2 `AsyncLogger` | spdlog、quill、Rust `tracing` |
| 存储引擎 | InnoDB（C/C++）、PostgreSQL（C）、LevelDB/RocksDB（C++） | RocksDB、Redb、Rust `sled` 等 |
| 消息队列 | Kafka、RocketMQ、Pulsar | Redpanda（C++）、Aeron（C++/Java）、librdkafka、NATS（Go） |
| 共识/协调 | etcd（Go）、ZooKeeper（Java） | braft、NuRaft、raft-rs、etcd |
| 运行时调度 | Go GMP、Tokio | Tokio、Seastar、Folly、Rust async runtime |

> 结论：**主线用 C++/Rust 的机制和代码，Java 作为“官方实现/最佳样本”对照**。这样既贴近你的技术栈，也不丢掉 Java 生态里最值得学的设计。

### 1.2 代码文件预算

- **单个代码文件不超过 600 行**；超过就按职责拆分，而不是按行数硬切。
- 推荐拆分：`types/common`、`wal`、`memtable`、`sstable`、`engine`、`main`（入口/测试）。
- `main.cpp` 只保留入口、场景编排和测试；业务实现放到独立 `.hpp/.cpp`。
- CMake 明确列出源文件；不要用“一个巨型头文件 + 一个巨型 main”交差。
- 文章里要给出文件结构和每个文件的职责。

## 2. 核心内容地图（8 个模块）

| 周 | 主题 | 核心问题 | 核心单元 |
|---|---|---|---|
| W1 | 执行与并发底座 | 任务如何被接纳、排队、执行、拒绝和关闭？ | 01–07 |
| W2 | 存储引擎与数据库内核 | 数据如何落盘、索引、并发可见、崩溃恢复？ | 08–14 |
| W3 | Redis 专题 | 单线程为什么快？复制、集群、缓存一致性怎么成立？ | 15–21 |
| W4 | 消息队列 | 日志如何组织？如何做投递语义、重平衡和存算分离？ | 22–28 |
| W5 | 协调、RPC 与韧性 | 共识、服务发现、限流、熔断如何组合成稳定系统？ | 29–35 |
| W6 | 调度与运行时 | 线程/协程/任务如何被调度？分布式任务如何不重复？ | 36–42 |
| W7 | 可观测性与扩展性 | 日志、指标、追踪、背压、关闭、插件如何工程化？ | 43–49 |
| W8 | 架构综合与落地 | 配置、测试、性能、分片、隔离如何进入真实项目？ | 50–56 |

> **数据库部分读得吃力？** 先读 [数据库基础补丁](step1/week-02-storage/00-database-primer.md)。它用“作业本 / 书桌 / 日记本 / 收据堆”的类比，把页、Buffer Pool、WAL、LSN、B+ 树、LSM、MVCC 先串成一条线；第一遍可以跳过源码和代码。

### 四个阶段与工作坊

60 次课不是把 56 个核心单元简单拉长，而是在每 14 个核心单元后加一个**阶段工作坊**，用来压测、复盘和迁移：

| 阶段 | 核心单元 | 阶段工作坊 | 重点 |
|---|---|---|---|
| 1 | Day 01–14 | **工作坊 A**：存储引擎压测与崩溃恢复 | 给 Mini KV 注入断电/部分写，测恢复时间与写放大 |
| 2 | Day 15–28 | **工作坊 B**：消息系统故障注入 | 重复、乱序、积压、消费者崩溃，验证 Outbox 与幂等 |
| 3 | Day 29–42 | **工作坊 C**：调度与锁的混沌实验 | 时钟偏移、网络分区、lease 过期，验证 fencing |
| 4 | Day 43–56 | **工作坊 D**：个人项目迁移工作坊 | 选 3 个模式做 PoC、设计评审、30 天落地计划 |

顺序是：`Day 01–14 → 工作坊 A → Day 15–28 → 工作坊 B → Day 29–42 → 工作坊 C → Day 43–56 → 工作坊 D`。

4 ×（14 + 1）= **60 次**；每两天一次，约 **120 天**。

完整逐次清单见 **[ROADMAP.md](ROADMAP.md)**。

### 为什么这样排序

- **先单机，后分布式**：线程池、事件循环、存储引擎是后面所有中间件的底座。没理解 WAL 和 LSM，就很难真正理解 Kafka 的持久化与 Redis 的 AOF。
- **先机制，后策略**：W1–W2 讲“怎么工作”，W3–W6 讲“在复制、分片、共识、调度下如何取舍”，W7–W8 讲“如何观测、关闭、测试和落地”。
- **每个阶段一次组合**：每 14 个核心单元后停下来，把本周/本阶段的机制拼成一个能跑、能坏、能恢复的小系统。孤立地记知识点没有用，能组合才有用。
- **隔日节奏**：每次 90–120 分钟，中间留一天消化。深度学习需要“间隔”，不是把一天塞满。

## 3. 每次闭环

每篇课文都按同一节奏组织：

```text
问题与结论
  → 一句话直觉 / 生活类比
  → 设计背景（约束、失败案例）
  → 架构与数据流（图）
  → 源码关键路径（方法名/状态机）
  → 3–6 个可迁移技巧
  → 反例与边界
  → C++/Rust 最小实现
  → 复用清单 + 练习 + 自测
```

建议每次按这个顺序使用：

0. **如果进入新 week，先读 `00-primer.md`**，只求建立画面，不抠源码。
1. **先读“一句话直觉/生活类比”**，能用自己的话解释“它在干什么”，再往下。
2. **先不看代码**，读“背景”和“架构”，自己在纸上画一遍数据流。
3. 读“源码关键路径”，把方法名和状态迁移记下来；不要逐行读整个文件。
4. 编译并运行本次代码，先跑通，再做一次“破坏性实验”（改容量、改超时、注入异常、杀进程）。
5. 把文章最后的“模式卡片”用自己的话重写一遍，贴到自己的笔记里。
6. 在 `ROADMAP.md` 勾选本次进度，写一句“我这次真正学到的”。

> 如果基础不牢，先走“直觉轨道”：只读“一句话直觉 + 架构图 + 模式卡片”，跳过源码和代码；第二遍再走“源码轨道”。**先有画面，再抠细节。**
>
> 学习效果不取决于读了多少，而取决于你是否能**预测**系统在边界条件下的行为。

### 3.1 学习会话怎么分

定时任务不必每节课都新开会话。按**知识块**来：

- **同一 W 内连续的核心课**：共用一个课程会话，保留上下文；
- **明显跨主题/跨 W**：另开一个会话，避免把不相关的内容塞在一起；
- **单节独立主题**：可以自由新开，也可以并入相邻知识块。

当前 W3 · Redis 专题（Day 17–21）已经切换到一个**专用课程会话**；进入 W4 消息队列时，再按关联性决定是否另开。

> 会话只是上下文辅助；`README.md`、`ROADMAP.md` 和每天的课文/代码才是最终事实来源。

## 4. 目录约定

```text
ArchDesign/
├── README.md
├── ROADMAP.md
├── templates/
│   ├── lesson-template.md
│   ├── review-template.md
│   ├── workshop-template.md
│   └── week-primer-template.md
├── step1/
│   ├── week-01-foundations/      # Day 01–07：执行与并发底座
│   │   ├── day-001-thread-pool/
│   │   │   ├── README.md
│   │   │   └── code/
│   │   ├── day-002-redis-event-loop/
│   │   ├── ...
│   │   └── day-007-observable-executor/
│   ├── week-02-storage/          # Day 08–14：存储引擎与数据库内核
│   │   ├── 00-database-primer.md
│   │   ├── day-008-lsm-tree/
│   │   ├── ...
│   │   ├── day-014-mini-kv/
│   │   └── workshop-a-storage-recovery/   # 工作坊 A：压测 + 崩溃恢复（43 个场景）
│   ├── week-03-redis/            # Day 15–21
│   │   ├── 00-primer.md
│   │   └── ...
│   ├── week-04-messaging/        # Day 22–28（00-primer.md 已就绪）
│   ├── week-05-coordination/     # Day 29–35（00-primer.md 已就绪）
│   ├── week-06-runtime/          # Day 36–42（00-primer.md 待生成）
│   ├── week-07-observability/    # Day 43–49（00-primer.md 待生成）
│   └── week-08-architecture/     # Day 50–56（00-primer.md 待生成）
├── step2/                        # 中间件与网络库的每日源码课、实验与复盘
│   ├── README.md
│   ├── ROADMAP.md
│   ├── week-01-qdrant/
│   └── week-02-muduo/
└── workshops/                    # Step 1 工作坊索引与通用约定
    └── README.md
```

**每个新 week 必须先有 `00-primer.md`，否则不进入该 week 的第一课。**

Primer 不讲源码，先用生活类比、术语翻译和概念图建立画面；模板见 [week-primer-template.md](templates/week-primer-template.md)。W2 的 primer 命名为 `00-database-primer.md`。

后续每次新增到 `step1/week-XX-<theme>/day-XXX-<topic>/`；工作坊放在同一周目录下的 `workshop-<X>-<topic>/`，不覆盖旧内容。每篇课文自包含：不依赖聊天记录，也能独立复习。

## 5. 当前进度

**总进度：30 / 60（核心 29/56，工作坊 1/4）**

- [x] **Day 01 · 线程池：把并发关进笼子** — [文章](step1/week-01-foundations/day-001-thread-pool/README.md) · [代码](step1/week-01-foundations/day-001-thread-pool/code/)
- [x] **Day 02 · Redis 事件循环** — [文章](step1/week-01-foundations/day-002-redis-event-loop/README.md) · [代码](step1/week-01-foundations/day-002-redis-event-loop/code/)
- [x] **Day 03 · 时间轮** — [文章](step1/week-01-foundations/day-003-timing-wheel/README.md) · [代码](step1/week-01-foundations/day-003-timing-wheel/code/)
- [x] **Day 04 · 异步日志** — [文章](step1/week-01-foundations/day-004-async-logging/README.md) · [代码](step1/week-01-foundations/day-004-async-logging/code/)
- [x] **Day 05 · 内存分配器** — [文章](step1/week-01-foundations/day-005-memory-allocator/README.md) · [代码](step1/week-01-foundations/day-005-memory-allocator/code/)
- [x] **Day 06 · 无锁环形队列 / Disruptor** — [文章](step1/week-01-foundations/day-006-lock-free-ring/README.md) · [代码](step1/week-01-foundations/day-006-lock-free-ring/code/)
- [x] **Day 07 · 阶段实验：有界、可观测的任务处理管线** — [实验指导](step1/week-01-foundations/day-007-observable-executor/README.md) · [阅读顺序](step1/week-01-foundations/day-007-observable-executor/STUDY_GUIDE.md) · [代码](step1/week-01-foundations/day-007-observable-executor/code/) · [实测报告](step1/week-01-foundations/day-007-observable-executor/EXPERIMENT_REPORT.md)（C++20 构建与 CTest 7/7 通过）
- [x] **Day 08 · LSM-tree：用顺序写换随机写** — [文章](step1/week-02-storage/day-008-lsm-tree/README.md) · [代码](step1/week-02-storage/day-008-lsm-tree/code/)
- [x] **Day 09 · WAL 与 group commit：fsync 的批量艺术** — [文章](step1/week-02-storage/day-009-wal-group-commit/README.md) · [代码](step1/week-02-storage/day-009-wal-group-commit/code/)
- [x] **Day 10 · Buffer Pool：数据库的页缓存** — [文章](step1/week-02-storage/day-010-buffer-pool/README.md) · [代码](step1/week-02-storage/day-010-buffer-pool/code/)
- [x] **Day 11 · B+ 树页面：索引的物理结构** — [文章](step1/week-02-storage/day-011-bplus-tree-page/README.md) · [代码](step1/week-02-storage/day-011-bplus-tree-page/code/)
- [x] **Day 12 · MVCC：快照读与版本链** — [文章](step1/week-02-storage/day-012-mvcc/README.md) · [代码](step1/week-02-storage/day-012-mvcc/code/)
- [x] **Day 13 · ARIES：崩溃恢复的教科书** — [文章](step1/week-02-storage/day-013-aries/README.md) · [代码](step1/week-02-storage/day-013-aries/code/)（C++20 构建与 CTest 9/9 通过）
- [x] **Day 14 · 周复盘：Mini KV Engine** — [文章](step1/week-02-storage/day-014-mini-kv/README.md) · [代码](step1/week-02-storage/day-014-mini-kv/code/)
- [x] **工作坊 A · 存储引擎压测与崩溃恢复** — [实验报告](step1/week-02-storage/workshop-a-storage-recovery/README.md) · [代码](step1/week-02-storage/workshop-a-storage-recovery/code/)（43 个场景 / 3 组基准，安全配置 36 个严格场景 0 丢失；C++20 构建与 CTest 1/1 通过，约 25 秒）
- [x] **Day 15 · 渐进式 rehash：大字典不能一次搬完** — [文章](step1/week-03-redis/day-015-incremental-rehash/README.md) · [代码](step1/week-03-redis/day-015-incremental-rehash/code/)（C++20 构建与 CTest 11/11 通过；20 万插入 p99 0.6µs，一次性 rehash 13.9ms）
- [x] **Day 16 · 过期删除与内存淘汰：内存满了，谁该走？** — [文章](step1/week-03-redis/day-016-expire-evict/README.md) · [代码](step1/week-03-redis/day-016-expire-evict/code/)（C++20 构建与 CTest 14/14 通过；10 万过期键主动回收 310 个周期 / 模拟 31s，采样 5 淘汰真冷 20% 命中 68.7%）
- [x] **Day 17 · RDB 与 AOF：快照、COW 与日志重写** — [文章](step1/week-03-redis/day-017-rdb-aof/README.md) · [代码](step1/week-03-redis/day-017-rdb-aof/code/)（C++20 构建与 18/18 CTest 通过；5 万 key RDB 2.49MB，COW 改 64/1024 页复制 448KB，AOF 3.33MB → 649KB）
- [x] **Day 18 · 主从复制：PSYNC、backlog 与断点续传** — [文章](step1/week-03-redis/day-018-replication/README.md) · [代码](step1/week-03-redis/day-018-replication/code/)（C++20 构建与 14/14 CTest 通过；10 万条 SET offset=4.58MB，backlog 1MB，部分续传 457KB）
- [x] **Day 19 · Redis Cluster：槽、重定向与去中心化故障转移** — [文章](step1/week-03-redis/day-019-cluster/README.md) · [代码](step1/week-03-redis/day-019-cluster/code/)（C++20 构建与 14/14 CTest 通过；100 万 key 槽计算 53ms，三主分布约 33.3 万，10 万 GET 20ms）
- [x] **Day 20 · Streams：消费者组与 PEL** — [文章](step1/week-03-redis/day-020-streams/README.md) · [代码](step1/week-03-redis/day-020-streams/code/)（C++20 构建与 14/14 CTest 通过；10 万 XADD 18.5ms，PEL 10 万，XAUTOCLAIM 54ms）
- [x] **Day 21 · 周复盘：缓存架构的五个坑** — [文章](step1/week-03-redis/day-021-cache-pitfalls/README.md) · [代码](step1/week-03-redis/day-021-cache-pitfalls/code/)（C++20 构建与 14/14 CTest 通过；100 万命中约 18ms，8 并发只回源 1 次，10 万穿透查询 0 次 DB）
- [x] **Day 22 · Kafka 日志：分段、索引与零拷贝** — [文章](step1/week-04-messaging/day-022-kafka-log/README.md) · [代码](step1/week-04-messaging/day-022-kafka-log/code/)（C++20 构建与 14/14 CTest 通过；10 万 append 9.5ms，10 万条读 1.35ms，稀疏索引 100 万 lookup 8.1ms）
- [x] **Day 23 · Kafka Producer：批量、重试与幂等** — [文章](step1/week-04-messaging/day-023-kafka-producer/README.md) · [代码](step1/week-04-messaging/day-023-kafka-producer/code/)（C++20 构建与 14/14 CTest 通过；10 万条 send 约 14ms，336 batch，幂等 flush 约 13ms）
- [x] **Day 24 · Kafka Consumer Group：重平衡与位移** — [文章](step1/week-04-messaging/day-024-consumer-group/README.md) · [代码](step1/week-04-messaging/day-024-consumer-group/code/)（C++20 构建与 14/14 CTest 通过；10 万 partition range 3.4ms，cooperative 31.3ms，20k offset commit 2.8ms）
- [x] **Day 25 · RocketMQ：CommitLog + ConsumeQueue** — [文章](step1/week-04-messaging/day-025-rocketmq-commitlog/README.md) · [代码](step1/week-04-messaging/day-025-rocketmq-commitlog/code/)（C++20 构建与 14/14 CTest 通过；10 万 put 38.5ms，10 万 CQ 重建 31.2ms）
- [x] **Day 26 · Pulsar：存算分离与 BookKeeper** — [文章](step1/week-04-messaging/day-026-pulsar-bookkeeper/README.md) · [代码](step1/week-04-messaging/day-026-pulsar-bookkeeper/code/)（C++20 构建与 14/14 CTest 通过；5 万 publish 9ms，50 ledger，offload 49 个 5ms）
- [x] **Day 27 · 可靠投递：至少一次、幂等与 Outbox** — [文章](step1/week-04-messaging/day-027-reliable-delivery/README.md) · [代码](step1/week-04-messaging/day-027-reliable-delivery/code/)（C++20 构建与 14/14 CTest 通过；5 万订单 26.7ms，5 万消费 29.1ms，1 万重复去重 3.6ms）
- [x] **Day 28 · 周复盘：Mini Broker** — [文章](step1/week-04-messaging/day-028-mini-broker/README.md) · [代码](step1/week-04-messaging/day-028-mini-broker/code/)（C++20 构建与 14/14 CTest 通过；10 万 produce 13.6ms，10 万 fetch 11.8ms）
- [x] **Day 29 · Raft 选举与日志复制** — [文章](step1/week-05-coordination/day-029-raft-election/README.md) · [代码](step1/week-05-coordination/day-029-raft-election/code/)（C++20 构建与 14/14 CTest 通过；1 万条命令复制 2.3ms，3 节点日志一致）
- [ ] **Day 30 · Raft 读、快照与成员变更** — 下一次（2026-12-18 19:00）
- [ ] 工作坊 B–D

完整 60 次课见 [ROADMAP.md](ROADMAP.md)。

## 6. 如何“继续下一次”

每次只需要说：

```text
继续下一次
```

或者指定调整：

```text
继续 Day 02，但我更想先学日志，把顺序换一下
```

我会：

1. 读取 `ROADMAP.md` 中对应条目和上一篇的“下次预习”；
2. 在 `step1/week-XX-<theme>/day-XXX-<topic>/`（工作坊则在同一周目录下的 `workshop-<X>-<topic>/`）新增文章与代码；
3. 更新 `ROADMAP.md` 和本页进度；
4. 保证新代码可编译、可运行，并给出验证命令。

如果某次想改成纯 Rust、或想深入某个生产问题（例如“我们线上线程池队列积压”），直接在当次请求里说明即可。

## 7. 每次交付标准

一篇合格的课文必须包含：

- [ ] 设计背景：至少一个真实约束或失败模式，而不是“因为它很流行”。
- [ ] 架构图：数据流/状态机/时序，至少一张。
- [ ] 源码坐标：具体到文件、类、方法或协议字段。
- [ ] 关键技巧：3–6 条，并说明代价和适用边界。
- [ ] 可运行代码：C++20 或 Rust；不能运行时必须明确标注伪代码/平台限制。
- [ ] 反例：至少一个“看起来对但会出事”的用法。
- [ ] 复用清单：接口、测试、监控三个维度各至少一条。
- [ ] 自测题：能从文章中找到依据，但不需要背诵。

## 8. 代码环境

- 主要语言：**C++20**；第二语言：**Rust**；**Java 仅用于官方源码/概念参考**，不作为练习实现语言。
- 构建：CMake ≥ 3.20 + 任意 C++20 编译器（GCC 11+/Clang 14+/MSVC 19.30+）。
- 平台：示例优先跨平台；涉及 `epoll`、`io_uring`、`fork` 等 Linux 特性时会明确标注“仅 Linux”。
- 并发示例默认链接线程库；Windows 下使用 MinGW/GCC 或 MSVC 均可。
- 代码追求“**最小可运行、可修改、可测试**”，不追求生产级完整度；生产化缺口会在文中列出。

Day 01 已验证环境：

```text
Windows 11 + MinGW-w64 g++ (UCRT64) + CMake
编译选项：-std=c++20 -Wall -Wextra -Wpedantic
```

## 9. 三条学习原则

1. **先问约束，再看方案。** 同一个“单线程”在 Redis 是优势，在数据库写入路径可能是瓶颈；脱离约束记结论没有意义。
2. **区分机制与策略。** 线程池的“队列 + 工作线程”是机制，“队列多长、满了怎么办”是策略。可复用的一般是机制和取舍方法，不是参数。
3. **每学一个设计，至少找一个反例。** 能说清“什么时候不该用”，才算真正掌握。

---

从 **[Day 01](step1/week-01-foundations/day-001-thread-pool/README.md)** 开始。
