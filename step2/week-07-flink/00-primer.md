---
week: 7
theme: "Apache Flink 流图、事件时间、状态与容错恢复"
days: "43–49"
status: ready
---

# Week 07 入门 · Apache Flink 流图、事件时间、状态与容错恢复

从一条无界订单事件流开始。多路分区源并发读取带事件时间戳的记录，经过 `Map -> Filter` 算子链后按 `user_id` 经 KeyGroup 哈希重分区落入对应并行子任务，再进入事件时间滚动窗口累加状态并注册定时器。就在窗口即将触发时，上游某一路分区突然变慢，乱序和迟到记录接踵而至，下游又出现背压；与此同时 `CheckpointCoordinator` 发起周期性快照，随后任务在外部事务预提交前后突然崩溃重启。本周沿着这条主线，拆清 Apache Flink 如何同时管好**时间进度、分区状态与故障恢复后的端到端语义**。

阅读固定参考 Apache Flink [`release-1.20.1`](https://github.com/apache/flink/releases/tag/release-1.20.1)。上游核心采用 Java 编写，本周配套的 7 个实验全部采用自包含的 C++20 工程实现（复杂类均按独立 `.hpp` / `.cpp` 拆分，便于对照阅读），在 Linux 或 WSL2 上直接用 `cmake` + `ctest` 运行，**无需部署 JVM 或启动 Flink 集群**。进入本章前，可以把 Week 06 Envoy 的“无状态代理动态配置与故障隔离”与 Week 07 Apache Flink 的“有状态并行算子图 + 事件时间推进 + 异步屏障快照与两阶段提交”对照着看。 [Apache Flink release-1.20.1](https://github.com/apache/flink/releases/tag/release-1.20.1) · [Week 06 · Envoy 导读](../week-06-envoy/00-primer.md)

## 先画一条流计算从算子链到快照恢复的双平面主线

```mermaid
flowchart LR
    subgraph 数据面["数据面 · 流图执行与有状态计算"]
        S[Source<br/>多分区并发读取] --> CH[Operator Chain<br/>Forward 融合零网络跳]
        CH -->|KeyGroup 哈希分区| W[Watermark & Window<br/>事件时间 / 允许迟到]
        W --> KS[Keyed State & Timers<br/>按 key 隔离状态]
        KS --> BH[Barrier Handler<br/>Aligned / Unaligned]
        BH --> SINK[2PC Committer Sink<br/>preCommit / commit]
    end
    subgraph 控制面["控制面 · Checkpoint 协调"]
        CC[Checkpoint Coordinator<br/>触发 barrier / 收集 ACK] -->|注入 CheckpointBarrier| S
        BH -.->|上报算子与通道快照| CC
        CC -->|notifyCheckpointComplete| SINK
    end
```

Flink 的精确有状态流处理依赖三条核心不变量：
1. **算子链与 KeyGroup 确定性路由**：满足同并行度、单输入、`Forward` 等条件的相邻算子会被融合成同一条 Operator Chain，避免跨线程/网络序列化；跨链 `keyBy` 则先映射到固定数量的 `KeyGroup`（`max_parallelism` 决定），再按区间分配给物理子任务，使扩缩容（rescale）后仍可按 KeyGroup 精确迁移状态。
2. **事件时间推进与键控隔离**：`Watermark` 是单调递增的时间进度断言，多输入通道取活跃（非 idle）通道的最小值；窗口触发、允许迟到（`allowedLateness`）与侧输出（side output）完全由 Watermark 驱动。`Keyed State` 与 `InternalTimerService` 均以当前 key 为作用域严格隔离并支持同键同时间戳定时器去重。
3. **异步屏障快照（ABS）与外部副作用对齐**：Aligned checkpoint 通过阻塞先到通道保持状态切面一致；Unaligned checkpoint 在背压下允许屏障越过缓冲记录，把在途输入/输出通道数据一并写入快照，换取更低对齐延迟。对于外部系统，仅恢复内部算子状态只能做到 at-least-once，必须配合两阶段提交（2PC）在 `CheckpointCoordinator` 确认快照完成后才提交预提交事务，并在崩溃恢复时提交已完成的事务、回滚未完成的孤儿事务。

## 按七个问题读源码与实验

| 单元 | 读完/跑完能解释什么 | 代码与上游源码入口 |
|---|---|---|
| Day 43 · 流图、分区与算子链 | 相邻算子在哪些条件下融合成链？`KeyGroup` 如何在扩缩容时保持键归属稳定？`Rebalance` 为何会打散相同 key 的亲和性？ | [code/](day-043-stream-graph/code) · [StreamGraphGenerator.java](https://github.com/apache/flink/blob/release-1.20.1/flink-streaming-java/src/main/java/org/apache/flink/streaming/api/graph/StreamGraphGenerator.java) · [StreamingJobGraphGenerator.java](https://github.com/apache/flink/blob/release-1.20.1/flink-streaming-java/src/main/java/org/apache/flink/streaming/api/graph/StreamingJobGraphGenerator.java) · [KeyGroupStreamPartitioner.java](https://github.com/apache/flink/blob/release-1.20.1/flink-streaming-java/src/main/java/org/apache/flink/streaming/runtime/partitioner/KeyGroupStreamPartitioner.java) |
| Day 44 · 事件时间与 watermark | 乱序事件如何由 `BoundedOutOfOrderness` 控制触发时机？窗口触发后迟到事件如何按 `allowedLateness` 更新或转入侧输出？单通道停滞（idle）如何拖慢全局 Watermark？ | [code/](day-044-event-time-watermark/code) · [BoundedOutOfOrdernessWatermarks.java](https://github.com/apache/flink/blob/release-1.20.1/flink-core/src/main/java/org/apache/flink/api/common/eventtime/BoundedOutOfOrdernessWatermarks.java) · [WindowOperator.java](https://github.com/apache/flink/blob/release-1.20.1/flink-streaming-java/src/main/java/org/apache/flink/streaming/runtime/operators/windowing/WindowOperator.java) |
| Day 45 · Keyed State 与定时器 | `ValueState` / `ListState` 如何随 `currentKey` 自动隔离？事件时间与处理时间定时器如何去重、取消与按序触发？状态与定时器快照恢复后如何衔接？ | [code/](day-045-keyed-state-timers/code) · [HeapKeyedStateBackend.java](https://github.com/apache/flink/blob/release-1.20.1/flink-runtime/src/main/java/org/apache/flink/runtime/state/heap/HeapKeyedStateBackend.java) · [InternalTimerServiceImpl.java](https://github.com/apache/flink/blob/release-1.20.1/flink-streaming-java/src/main/java/org/apache/flink/streaming/api/operators/InternalTimerServiceImpl.java) |
| Day 46 · 多输入 Barrier 与 checkpoint | 一路输入迟到时 Aligned Barrier Handler 如何阻塞并缓存先到通道？全部通道对齐后快照切面包含哪些记录？新版本 barrier 提前到达时如何中止旧 checkpoint？ | [code/](day-046-checkpoint-barriers/code) · [SingleCheckpointBarrierHandler.java](https://github.com/apache/flink/blob/release-1.20.1/flink-streaming-java/src/main/java/org/apache/flink/streaming/runtime/io/checkpointing/SingleCheckpointBarrierHandler.java) · [AlternatingCollectingBarriers.java](https://github.com/apache/flink/blob/release-1.20.1/flink-streaming-java/src/main/java/org/apache/flink/streaming/runtime/io/checkpointing/AlternatingCollectingBarriers.java) · [CheckpointCoordinator.java](https://github.com/apache/flink/blob/release-1.20.1/flink-runtime/src/main/java/org/apache/flink/runtime/checkpoint/CheckpointCoordinator.java) |
| Day 47 · Unaligned checkpoint 与背压 | 背压场景下 Aligned 与 Unaligned 的对齐耗时与持久化字节量如何权衡？持久化在途输入/输出缓冲区在恢复时如何避免丢重？`alignedCheckpointTimeout` 如何动态降级？ | [code/](day-047-unaligned-checkpoint/code) · [AlternatingCollectingBarriersUnaligned.java](https://github.com/apache/flink/blob/release-1.20.1/flink-streaming-java/src/main/java/org/apache/flink/streaming/runtime/io/checkpointing/AlternatingCollectingBarriersUnaligned.java) · [ChannelStateWriterImpl.java](https://github.com/apache/flink/blob/release-1.20.1/flink-runtime/src/main/java/org/apache/flink/runtime/checkpoint/channel/ChannelStateWriterImpl.java) · [CheckpointBarrierHandler.java](https://github.com/apache/flink/blob/release-1.20.1/flink-streaming-java/src/main/java/org/apache/flink/streaming/runtime/io/checkpointing/CheckpointBarrierHandler.java) |
| Day 48 · 恢复与端到端处理语义 | 为何仅恢复算子状态仍会产生外部重复输出？2PC Sink 如何在 `preCommit` 与 `notifyCheckpointComplete` 之间衔接崩溃恢复，做到已提交必生效、未完成必回滚？ | [code/](day-048-recovery-and-sink/code) · [CheckpointCoordinator.java](https://github.com/apache/flink/blob/release-1.20.1/flink-runtime/src/main/java/org/apache/flink/runtime/checkpoint/CheckpointCoordinator.java) · [TwoPhaseCommitSinkFunction.java](https://github.com/apache/flink/blob/release-1.20.1/flink-streaming-java/src/main/java/org/apache/flink/streaming/api/functions/sink/TwoPhaseCommitSinkFunction.java) · [CommitterOperator.java](https://github.com/apache/flink/blob/release-1.20.1/flink-streaming-java/src/main/java/org/apache/flink/streaming/runtime/operators/sink/CommitterOperator.java) |
| Day 49 · 周复盘：可恢复的窗口聚合 | 如何组合多分区重放源、KeyGroup 路由、乱序窗口、Unaligned Checkpoint 与 2PC Sink，在慢输入与多时点进程崩溃下精确匹配无故障基线结果？ | [code/](day-049-stateful-window-lab/code) · [每日实验与验收](../ROADMAP.md#w7--apache-flink) |

## 在 Linux 或 WSL2 对照上游源码

```bash
(
  set -e
  flink_tmp=$(mktemp -d)
  trap 'rm -rf -- "$flink_tmp"' EXIT
  git clone --depth 1 --branch release-1.20.1 https://github.com/apache/flink.git "$flink_tmp/flink"
  rg -n "isChainable|onWatermark|processBarrier|preCommit" \
    "$flink_tmp/flink/flink-streaming-java/src/main/java/org/apache/flink/streaming/api/graph/StreamingJobGraphGenerator.java" \
    "$flink_tmp/flink/flink-streaming-java/src/main/java/org/apache/flink/streaming/runtime/operators/windowing/WindowOperator.java" \
    "$flink_tmp/flink/flink-streaming-java/src/main/java/org/apache/flink/streaming/runtime/io/checkpointing/SingleCheckpointBarrierHandler.java" \
    "$flink_tmp/flink/flink-streaming-java/src/main/java/org/apache/flink/streaming/api/functions/sink/TwoPhaseCommitSinkFunction.java"
)
```

## 周复盘验收

- **流图与时间推进。** 验证相同 key 经 `KeyGroup` 稳定路由到同一子任务，且扩缩容后 `key_group` 不变；验证乱序事件、允许迟到更新、超期侧输出与多通道 idle 推进符合预期。
- **对齐与背压权衡。** 在慢输入通道下对照 Aligned 与 Unaligned Checkpoint，确认后者对齐等待降为 0 并在恢复时无损无重回放在途通道数据。
- **端到端恢复语义。** 分别在未完成 checkpoint 前、以及 `preCommit` 完成后 `notifyCheckpointComplete` 前注入崩溃重启，验证外部存储最终提交结果与无故障基线严格一致（精确一次）。

可直接进入 [Day 43 · 流图、分区与算子链](day-043-stream-graph/code) 开始运行本周实验。 [Step 2 路线图](../ROADMAP.md#w7--apache-flink)
