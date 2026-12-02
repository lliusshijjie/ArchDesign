---
day: "06"
delivered_on: "2026-12-02"
title: "Segment 与索引生命周期"
tool: "Qdrant v1.15.0"
source:
  - "lib/collection/src/update_handler.rs: update_worker_fn, launch_optimization"
  - "lib/collection/src/collection_manager/optimizers/merge_optimizer.rs: MergeOptimizer::check_condition"
  - "lib/collection/src/collection_manager/optimizers/segment_optimizer.rs: optimize, build_new_segment, optimize_segment_propagate_changes"
  - "lib/collection/src/collection_manager/holders/proxy_segment.rs: move_if_exists, search_batch, delete_point"
  - "lib/collection/src/collection_manager/holders/segment_holder.rs: swap_new, LockedSegment::drop_data"
  - "lib/collection/src/collection_manager/search_result_aggregator.rs: update_point_versions, update_batch_results"
patterns:
  - "后台重建和读写路由分离"
  - "复制期间隔离写入并补交变更"
  - "用操作版本隐藏过期记录"
  - "先切换段集合再回收旧资源"
prerequisites:
  - "Day 01 精确 Top-K"
  - "Day 04 候选过滤"
  - "Day 05 原始向量与量化索引"
estimated_minutes: 115
primary_language: "C++20"
secondary_language: "Rust"
---

# Day 06 · Segment 与索引生命周期

> 后台复制可以耗时很久。发布前必须把复制期间的变化和新段对齐，让最后一次发布前查询与第一次发布后查询看到同样的有效记录。

## 0. 本次问题

工单库持续接收写入，某些小段积累到值得建 HNSW，某些段的删除比例已高到值得重建。后台合并可能持续几秒甚至更久，同时用户还会修改向量、删除旧记录和创建新记录。

今天沿着一次重建追踪四个问题。

1. 新写入去哪里，搜索在重建期间读哪些段？
2. 如果删除发生在旧数据被复制之后，发布时怎样防止它恢复可见？
3. 哪些工作在后台进行，哪一步需要短暂锁定整个段集合？
4. 同一个 ID 同时出现在两个搜索结果里，版本和距离谁先决定结果？

## 0.5 手算一次切换

段 A 含 `1@7、2@8`，段 B 含 `3@9`，`@` 后为操作版本。查询原点时，三个点的距离依次为 1、2、4。压缩开始后，后台已复制这三个点，随后收到三次写入。

| 操作 | 新版本 | 可见结果的变化 |
|---|---:|---|
| 把 ID 1 的向量移动到距离 8 | 10 | 参考排名应使用新向量 |
| 删除 ID 2 | 11 | 从当前可见集合中消失 |
| 插入距离 0.5 的 ID 4 | 12 | 加入可见集合并成为最近点 |

此时需要保留新写入的数据与删除事实。仍在后台构建的段包含 `1@7、2@8` 的旧副本。发布时应把旧副本屏蔽或清理，继续让写段提供 ID 1 的新版本和 ID 4。预测当前 Top-3 为 `[4,3,1]`，切换前后应保持这一顺序。

## 1. 设计背景与约束

### 1.1 每个段有独立的向量与索引

Qdrant 的 collection 可以分成多个 shard，每个 shard 又包含若干 segment。一个 segment 有自己的向量与 payload 存储、索引和 ID 跟踪。可追加段接收新点，大段可在优化后使用 HNSW 等索引。查询会从多个段取局部结果，再在 shard 查询流程中合并候选。[Qdrant 存储](https://qdrant.tech/documentation/manage-data/storage/) · [Qdrant 优化器](https://qdrant.tech/documentation/ops-optimization/optimizer/)

| 后台动作 | 触发的典型情况 | 对查询与写入的影响 |
|---|---|---|
| 建索引 | 稠密向量数据达到 `indexing_threshold` | 新段可为更多查询提供 HNSW，但建图消耗 CPU、I/O 和空间 |
| 合并段 | 小段太多，查询需要分发和合并更多局部结果 | 减少段数，重建期间需要额外资源 |
| 压缩删除 | 删除标记积累，段的有效记录相对较少 | 重写数据后可回收部分空间，仍需保留最新的可见状态 |

`indexing_threshold` 影响重建后的段选择什么索引。Day 03 和 Day 04 的 `full_scan_threshold` 影响一条查询在现有段里选择扫描还是走图。即使某段已建 HNSW，也可能对少量过滤候选逐一打分。[优化器的建索引判断](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/optimizers/segment_optimizer.rs#L224) · [查询选路](../day-004-payload-filtering/README.md)

### 1.2 安全发布需要区分三个阶段

复制源数据、构建索引可能持续很久。临时写段让前台继续更新，查询仍可使用原段与变化后的记录。后台一旦拥有完整的新段，才短暂取得段集合的写锁，把最后的变更补完并替换段集合。旧数据的回收位于发布之后，已经持有旧引用的读者仍需要它。

同一次重建可能同时占用旧段、写段、待发布段和构建中的临时数据。优化器在开始前先检查磁盘空间，在复制与建索引阶段使用不同的资源额度。运行代价既取决于向量大小，也取决于重建期间积累了多少写入与删除。[检查磁盘空间](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/optimizers/segment_optimizer.rs#L102) · [复制与索引资源](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/optimizers/segment_optimizer.rs#L517)

### 1.3 先确定要读哪个模块

接到一张「优化后查询到了旧版本」的工单时，先找到段的读写与调度代码所在的 `lib/collection`。它接收上层 collection 与 shard 路由的操作，调用 `lib/segment` 提供的存储和索引。 [Qdrant 仓库导图](../00-primer.md#3-从请求入口找到本周在读的代码)

| 从这里进 | 追的对象 | 负责的决策 |
|---|---|---|
| `lib/collection/src/update_handler.rs` | `UpdateHandler`、`OptimizerSignal` | 哪次写入唤醒后台任务，何时有资源启动重建。 [写入处理](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/update_handler.rs#L691) · [调度入口](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/update_handler.rs#L270) |
| `collection_manager/optimizers/` | `MergeOptimizer`、`SegmentOptimizer`、`SegmentBuilder` | 哪些段要重建，怎样复制、建索引和补齐变化。 [段选择](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/optimizers/merge_optimizer.rs#L96) · [建段](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/optimizers/segment_optimizer.rs#L413) |
| `collection_manager/holders/` | `SegmentHolder`、`LockedSegment`、`ProxySegment` | 当前请求能看到哪些段，原段与写段的引用在哪里，何时可以替换和回收。 [段集合与引用](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/holders/segment_holder.rs#L46) · [代理持有的数据](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/holders/proxy_segment.rs#L43) |
| `collection_manager/segments_searcher.rs` | `SegmentsSearcher`、`BatchResultAggregator` | 查询如何拿到各段的候选，怎样判断返回候选里的版本新旧。 [段内读入口](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/segments_searcher.rs#L636) · [合并版本](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/search_result_aggregator.rs#L60) |

读这条路径时要分开记两个标识。点 ID 和操作版本决定某条记录是否该可见。holder 中的 `SegmentId` 用来查找已经注册的段，`swap_new` 会给新条目分配新 ID。定位一个返回错误的点，要能同时回答它来自哪个段、记录自己的版本是多少。[段 ID 的替换](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/holders/segment_holder.rs#L287)

## 2. 重建与读路由

```mermaid
flowchart TD
    H[段集合指向原段] --> P[为原段挂代理并创建共享写段]
    P --> B[在后台复制原段与建索引]
    P --> W[前台写入写段，记录旧记录的隐藏标记]
    W --> R[代理查询原段和写段]
    B --> D[在写锁内补齐晚到变更]
    W --> D
    D --> S[新段替换代理，保留需要的写段]
    S --> G[释放锁后回收旧数据]
```

| 时点 | 新查询使用的段 | 原段上的 ID 1 与 2 | 新数据位置 |
|---|---|---|---|
| 复制前 | A、B | `1@7、2@8` 可见 | 写段为空 |
| 后台复制后收到更新 | A、B 的代理及共享写段 | 代理屏蔽两个旧 ID 的旧记录 | `1@10、4@12` 与 ID 2 的删除状态 |
| 发布后 | 优化段 C 与写段 | C 已处理旧副本的删除 | 写段继续承载新的向量 |

这里的关键约束有两个。版本更新或删除一旦生效，后续查询就应按该状态处理旧副本。没有新写入的发布切换本身也应保持已有结果。实验采用固定读取视图查看这两条性质。

### 2.1 顺着一次晚到删除读三条路径

下面只放大删除发生在第一轮变更处理以后、最终发布以前的窗口。重点读写线程往哪里记状态，查询拿哪个对象读，优化任务在什么时候锁住 holder。

```mermaid
sequenceDiagram
    participant O as 后台优化任务
    participant H as SegmentHolder
    participant W as 前台写入
    participant P as ProxySegment
    participant R as 段内查询
    O->>H: 注册代理
    O->>O: 构建新段，先处理已知变更
    W->>P: 按操作版本删除点 2
    P->>P: 更新原段屏蔽状态并处理写段
    R->>H: 读取当前段集合
    H-->>R: 持有代理引用
    R->>P: 搜索原段和写段
    P-->>R: 点 2 已被屏蔽
    O->>H: 取得写锁
    O->>O: 将点 2 的删除补到候选新段
    O->>H: 换入新段与需要保留的写段
    O->>O: 解锁后等待旧引用并回收
```

## 3. Qdrant v1.15.0 源码关键路径

选中两个原始段，追 `SegmentOptimizer::optimize`。关注长时间复制时，哪个对象持有旧数据，哪个对象接收变化，以及谁负责最后的发布。

### 3.0 从一次写操作追到后台优化任务

`update_worker_fn` 收到更新后调用 `CollectionUpdater::update`。成功时发送携带操作序号的 `OptimizerSignal::Operation`。运行优化的另一端在 `optimization_worker_fn`，由 `launch_optimization` 调用各 optimizer 的 `check_condition`。以 `MergeOptimizer` 为例，它检查哪些是原段、哪些已被排除，以及段数是否需要合并。选出候选后，调度仍要取得 I/O 资源额度，并把执行状态记入 tracker。「写入已执行」「任务已启动」「新段已发布」因此有各自的检查位置。[更新到信号](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/update_handler.rs#L691) · [优化 worker](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/update_handler.rs#L556) · [选段和额度](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/update_handler.rs#L270) · [合并条件](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/optimizers/merge_optimizer.rs#L96)

### 3.1 注册代理，给写入留出位置

`optimize` 先检查候选仍在 holder 内，且都是尚未被代理的原始段。接着创建 `tmp_segment`、共享变更记录，给每个原段构造一个 `ProxySegment`。代理都引用同一个临时写段。在段集合写锁下，`swap_new` 用代理替换原条目。后续耗时的复制在这次短暂替换之外进行。[优化入口与临时段](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/optimizers/segment_optimizer.rs#L594) · [挂载代理](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/optimizers/segment_optimizer.rs#L640)

### 3.2 在旧段旁保留可读的新版本

代理更新原段已有的 ID 时，`move_if_exists` 先搬向量与 payload 到写段，并记录原段中需要隐藏的副本，随后在写段执行 `upsert_point`。`delete_point` 更新删除记录和本段的屏蔽状态，也对写段尝试删除。对查询，`search_batch` 给原段使用删除位图或追加排除 ID 的过滤条件，再附上写段的结果。因而后台已复制的旧副本和前台当前可见的结果可以处在不同状态。[转移与版本](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/holders/proxy_segment.rs#L142) · [代理搜索](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/holders/proxy_segment.rs#L384) · [升级与删除](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/holders/proxy_segment.rs#L502)

### 3.3 后台复制和建索引，锁内处理最后的差量

`build_new_segment` 用 `SegmentBuilder` 读取原段数据并构建新段。它先应用一批索引变更与删除。随后 `optimize_segment_propagate_changes` 在锁外记录已经处理过的项，在取得 `segments.write()` 后再次检查变更，把尚未处理的删除应用到新段。这是防止**复制后到达的删除**在切换时被遗漏的窗口。这里的顺序也有意义。先处理 payload 索引变更，再处理点删除，因为后者会推进段版本，可能导致旧序号的索引变更被忽略。[建段与第一轮处理](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/optimizers/segment_optimizer.rs#L413) · [锁内补齐差量](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/optimizers/segment_optimizer.rs#L761)

### 3.4 持锁替换，解锁后再回收

保留段集合写锁时，`optimize` 用 `swap_new` 发布新段并摘除代理。写段非空，或集合中没有其它可追加段时，会将写段加入 holder。之后释放锁，再对旧的代理与原段执行 `drop_data`。`LockedSegment::drop_data` 还要等共享引用可释放，超时可以报错。这把查询路由已切换和旧文件已回收区分为两个可观察的时点。若重建失败，`handle_cancellation` 走恢复原段、保留非空写段的路径。[发布与回收](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/optimizers/segment_optimizer.rs#L694) · [旧段引用](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/holders/segment_holder.rs#L107) · [取消处理](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/optimizers/segment_optimizer.rs#L381)

### 3.5 版本决定哪个候选有资格参与排名

`SegmentsSearcher` 拿到各段返回的候选后，先叫 `update_point_versions` 收集已返回候选中每个 ID 的最高版本。`update_batch_results` 再过滤旧版候选，交给结果队列。代理在搜索阶段负责压住旧副本与删除记录。聚合器只能比较收到的候选，遗漏的 ID 和已经被屏蔽的删除记录要在更早的阶段处理。实验用全量读取版本再排序，提供一个能手工核对的参考。[段结果聚合入口](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/segments_searcher.rs#L87) · [版本过滤](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/search_result_aggregator.rs#L60)

### 3.6 用上游测试逆向理解模块契约

在 Qdrant v1.15.0 的源码根目录，用符号定位入口，再从现有测试回到实现。

```text
rg -n 'fn (update_worker_fn|optimization_worker_fn|launch_optimization)' lib/collection/src/update_handler.rs
rg -n 'fn (optimize_segment_propagate_changes|swap_new|drop_data)' lib/collection/src/collection_manager
rg -n 'fn (test_writing|test_search_batch_equivalence_single)\(' lib/collection/src/collection_manager/holders/proxy_segment.rs
```

先读 `test_writing` 的 fixture，标出原段、写段和两个更新过的 ID。它依次执行版本 100、101 的 upsert 和版本 102 的删除，查出的结果必须含 ID 4、6，排除 ID 1，且每个 ID 只出现一次。再读 `test_search_batch_equivalence_single`，找出同一条查询为什么同时经过 `search` 和 `search_batch`，以及等价断言在哪。两条测试都可用于理解代理的搜索契约。要验证最终切换前的晚到删除，还应控制优化任务的发布时点，并检查切换后的新段。[写入后查询测试](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/holders/proxy_segment.rs#L1482) · [两种搜索入口的等价测试](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/holders/proxy_segment.rs#L1546)

## 4. 可迁移的设计技巧

| 做法 | 收益 | 成本和适用边界 |
|---|---|---|
| 用临时写段隔离正在复制的源段 | 重建可以继续，前台也能确认变化后的记录 | 同一查询可能读取多个来源，需要正确处理重复与删除 |
| 发布前再次读取变更 | 覆盖复制或第一轮处理之后的更新窗口 | 积累的变更越多，锁内的处理可能越长 |
| 用操作版本定义可见顺序 | ID 改动后的距离由新向量决定 | 各来源必须能比较版本，删除状态要与读路由协同 |
| 切换目录和释放资源分阶段 | 路由尽快恢复，慢回收移出持锁时间 | 会短期并存两代数据，需观测空间与引用持有时间 |
| 取消后台工作与保留前台写入分开 | 重建可取消、可重试 | 前台已写入的内容及删除状态要有明确的归属 |

## 5. 反例与边界

**复制完成便直接发布原来的副本。** 重建后的段仍可能包含刚删除的点。即使写段的查询视图仍能挡住它，遗漏的旧副本也会让后续清理更难验证。用在复制结束后注入删除的测试，直接检查待发布段是否已清掉旧值。

**用更高相似度决定保留哪个版本。** ID 1 的旧向量距离 0，新向量距离 8，另一个点距离 2。如果先选最佳分数再按 ID 去重，马上就会把过期的 ID 1 排到第一。用相同 ID 的操作版本解决资格，再在可见点中比较距离。

**把取消当成回滚前台操作。** 取消时可以丢弃尚未发布的构建结果。前台已经生效的插入与删除仍要通过读路径保持。下方实验直接注入取消，再验证重试发布与取消后的结果一致。实验使用内存快照按步骤推进，持久化和崩溃恢复需要独立的 WAL 与存储验证。

### 5.1 用现象决定第一个断点

限定在同一个本地 shard，先带上异常 point ID、操作序号和查询时点。用这些信息定位优先查看的状态。

| 现场现象 | 第一个排查点 | 期望看到的证据 |
|---|---|---|
| 写入了很多新点，迟迟看不到重建任务 | `launch_optimization` 中的 `check_condition` 与资源获取 | 段 ID 是否进入候选，是否拿到额度，tracker 是否已登记任务 |
| 代理阶段查到了已更新记录的旧向量 | `ProxySegment::move_if_exists` 与 `search_batch` | 写段上的新版本、原段上的屏蔽标记，及两部分各自返回的候选 |
| 删除在重建期间生效，刚切换就重新可见 | `optimize_segment_propagate_changes` 的末轮删除与 `swap_new` | 该 ID 的操作序号是否进入末轮差量，新段何时加入 holder |
| 新请求已经查询新段，磁盘上的旧段仍存在 | `LockedSegment::drop_data` | 是否仍有旧段引用、回收是否超时或失败 |

以第三行为变更评审练习。假设提交想减少锁内耗时，将末轮删除移到加锁之前。先在时序图上标出新出现的写入窗口，确定一个能触发它的同步点，再选择断言。最小测试应保留已有的代理读验证，并在第一次处理完成后注入删除，在新段发布后查同一个 ID。对照上游的代理单测和本课 C++ 参考试验，说明两者各验证了调用链的哪个边界。

## 6. C++20 实验

### 6.1 对照组与运行前预测

程序用包含操作版本的记录模拟段。只读数据由 `shared_ptr<const SegmentRows>` 持有，写段保存向量更新和删除占位记录。`begin_rebuild()` 生成待发布副本，`publish_rebuild()` 清理被新版本覆盖的旧记录后替换段集合。为让结果可复现，`read_view()` 持有旧段引用并复制写段状态。本实验的步骤都在同一个线程中显式推进，提供可手算的参考视图。Qdrant 实现则使用代理、锁和局部搜索结果聚合。

运行前预测三件事。后台已经复制，ID 2 这时被删除，发布后还会不会看见？同一个 ID 的旧版本评分更高，真正的 Top-1 是谁？如果后台重建取消后再重试，取消前已经追加的点是否仍在查询结果里？

| 文件 | 职责 |
|---|---|
| `code/segment_store.hpp` 与 `code/segment_store.cpp` | 记录版本、读视图、写段、合并发布与取消 |
| `code/lifecycle_lab.cpp` | 控制写入发生的时点，验证读结果与旧段的生命周期 |
| `code/main.cpp` | 选择 CTest 的三个场景 |
| Day 01 `top_k.cpp` | 对可见向量做精确 Top-K，直接复用原课的有界堆实现 |

### 6.2 运行

从仓库根目录运行。Windows 用 Python 3 和 Ninja 在系统临时目录构建。

```powershell
@'
from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess

source = Path('step2/week-01-qdrant/day-006-segment-lifecycle/code').resolve(strict=True)
with TemporaryDirectory(prefix='archdesign-day006-') as build:
    subprocess.run(['cmake', '-S', str(source), '-B', build, '-G', 'Ninja'], check=True)
    subprocess.run(['cmake', '--build', build, '--parallel', '2'], check=True)
    subprocess.run(['ctest', '--test-dir', build, '--output-on-failure', '-V'], check=True)
'@ | python -
```

<details>
<summary>WSL 运行命令</summary>

```bash
(
    set -e
    build_dir=$(mktemp -d -t archdesign-day006.XXXXXX)
    trap 'cmake -E remove_directory "$build_dir"' EXIT
    cmake -S step2/week-01-qdrant/day-006-segment-lifecycle/code -B "$build_dir"
    cmake --build "$build_dir" --parallel 2
    ctest --test-dir "$build_dir" --output-on-failure -V
)
```

</details>

### 6.3 实测 A · 复制后到达的三次写入

| 查询时点 | 只读段数 | 写段记录数 | Top-3 |
|---|---:|---:|---|
| 复制前 | 2 | 0 | `[1,2,3]` |
| 复制后，收到更新、删除与追加 | 2 | 3 | `[4,3,1]` |
| 发布新段后 | 1 | 3 | `[4,3,1]` |
| 仍持有复制前旧视图的读者 | 2 | 0 | `[1,2,3]` |

发布后的新只读段只留了 ID 3。ID 1 由写段提供新版本，ID 2 保留在写段的删除记录里，ID 4 仍由写段提供。旧视图释放前还能引用已经摘除的旧段，释放后 `retired segment released=1`。读视图的旧结果与新请求可见的数据变化能分别验证。

### 6.4 实测 B · 旧向量更近，结果仍由新版本决定

一份旧记录有 `ID 1@1`，距离 0，另一个段有 `ID 1@4`，距离 8。ID 2 距离 2。在保留两个段的读视图里，Top-1 为 `[2]`。合并后 Top-2 为 `[2,1]`，新段上的 ID 1 版本为 4。每次只给两个可见 ID 评分。

### 6.5 实测 C · 取消后重新构建

复制后删掉 ID 2，插入 ID 4。取消前、取消后、重试发布后三次查询都返回 `[4,1,3]`。取消后还保持两个旧段，重试发布后降到一个新段。两次视图切换均保留了追加和删除的效果。

2026-12-02 在 Windows 的 GCC 15.2 / Ninja 和 WSL Ubuntu 的 GCC 13.3 上各通过 **3/3**。两套结果一致，构建目录均在系统临时目录并已清理。

## 7. 如何迁移到自己的存储服务

- **接口**。明确写入确认后的可见时点，为后台任务提供独立的暂存、发布与取消操作。稳定的记录 ID 与可比较的操作版本应穿过查询与写入路径。
- **测试**。对照复制后删除、更新后改排名、取消重试和读者持有旧引用。检查最终数据与物理旧副本的清理条件。
- **观测**。记录段数、每段可用与删除点数、重建积压、复制和建索引耗时、发布锁持有时间以及旧文件回收耗时，并与查询 p95 对照。
- **变更**。调整建索引阈值前，先采集段大小与读写分布。阈值的对照应同时看前台代价、重建吞吐与高峰空间。

## 8. 练习

1. **基础**。在实验 A 的删除之后，再给 ID 2 追加一个距离 0.25 的新向量，预测发布前后各返回什么。
2. **进阶**。暂时移除 `publish_rebuild()` 对旧副本的清理。先预测当前 Top-K 是否还一样，再核对新只读段内剩了哪些 ID，解释为什么只查结果可能漏测物理状态。
3. **挑战**。设计一个测试，在第一轮应用删除后、取得发布锁前再删除一个点。写明你会记录哪两个时点和哪个版本，怎样同时验证晚到删除与旧段回收。

## 9. 自测

<details>
<summary>查看答案</summary>

1. **为什么需要在最后一次切换时补齐变更？** 复制和建索引都需要时间，第一轮应用变更之后仍可能有新删除或索引变更进入。锁内补齐后再切换，可以封住这段窗口。
2. **为什么旧段回收放在释放发布锁以后？** 新查询可以继续使用新段集合，回收方可以在锁外等待已有查询释放旧段引用。
3. **知道某个 ID 的旧向量更近，为何还要用新向量？** ID 的最新有效版本决定查询该比较哪一个向量。只有确认版本资格后，距离才决定排名。
4. **一个 segment 已建 HNSW，会不会仍走扫描？** 会。是否建索引是后台段状态，查询可以再按当次过滤候选规模选择路径。

</details>

## 10. 模式卡片

| 模式 | 解决的问题 | 成本与边界 |
|---|---|---|
| 后台复制与写段 | 源段重建时保持读写可用 | 并存多代数据，读路径需要处理变化 |
| 锁内补差后发布 | 切换前处理晚到写入和删除 | 要约束锁内工作量与变更积压 |
| 带版本合并和延迟回收 | 避免过期记录入选，保护在途读者 | 多段要共享可比较版本，旧引用影响回收时间 |

## 11. 下次预习

Day 07 做 Qdrant 源码周复盘。把 Day 01 的精确基线、Day 02 的图搜索和 Day 04 的过滤放进同一条可验证的检索链。先写出两个故障的预计表现。缩窄过滤条件时，哪些点会从可达范围消失？压低搜索宽度时，又有哪些点仍然合法，却在入围时提前丢失？
