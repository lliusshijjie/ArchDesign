---
week: 8
theme: "Fast DDS 发现、QoS 契约、零拷贝与实时通道"
days: "50–56"
status: ready
---

# Week 08 入门 · Fast DDS 发现、QoS 契约、零拷贝与实时通道

从一条没有中心 Broker 的机器人本机传感通道开始。雷达节点启动 `DomainParticipant` 并发布 `PointCloud` 主题，规划节点随后（或先于它）启动订阅，双方通过多播/域内发现自动识别彼此，逐项核对 `Reliability`、`Durability` 与 `Deadline` 等 QoS 契约是否兼容；匹配成功后，高帧率样本经共享内存（SHM）或 Data-Sharing 零拷贝池直接交到订阅端借用句柄（Loaned Sample），同时慢读端延迟归还可能耗尽槽位，而“停止发数据但进程仍存活”与“进程彻底崩溃”必须触发截然不同的状态通知。本周沿着这条主线，拆清 Fast DDS 如何**去中心化发现对端、用 QoS 约束投递成本，并区分数据节奏异常与实体失联**。

阅读固定参考 eProsima Fast DDS [`v3.6.3`](https://github.com/eProsima/Fast-DDS/releases/tag/v3.6.3)。上游采用 C++ 编写，本周配套的 7 个实验全部采用自包含的 C++20 工程实现（复杂类均按独立 `.hpp` / `.cpp` 拆分，便于对照阅读），在 Linux 或 WSL2 上直接用 `cmake` + `ctest` 运行，**无需安装 Fast DDS 或外部依赖库**。进入本章前，可以把 Week 07 Apache Flink 的“有状态并行算子图 + Checkpoint 容错恢复”与 Week 08 Fast DDS 的“去中心化点对点发现 + 有界缓存 + 零拷贝共享内存与实时监控”对照着看。 [Fast DDS v3.6.3](https://github.com/eProsima/Fast-DDS/releases/tag/v3.6.3) · [Week 07 · Apache Flink 导读](../week-07-flink/00-primer.md)

## 先画一条去中心化发现到零拷贝投递的双平面主线

```mermaid
flowchart LR
    subgraph 控制面["控制面 · 发现、匹配与健康监控"]
        PDP[PDP · Participant 发现<br/>domain_id / 存活宣告] --> EDP[EDP · Endpoint 发现<br/>topic / type / partition]
        EDP --> RXO[RxO QoS Matcher<br/>Reliability / Durability / Deadline]
        RXO --> MON[Deadline & Liveliness<br/>节奏超期 vs 租约失效]
    end
    subgraph 数据面["数据面 · 缓存与传输通道"]
        DW[DataWriter<br/>loanSample / publish] --> WH[WriterHistory<br/>KeepLast / KeepAll]
        WH --> TR[Transport / Data-Sharing<br/>UDP 4拷贝 / SHM 2拷贝 / 零拷贝池]
        TR --> RH[ReaderHistory<br/>read / take]
        RH --> DR[DataReader<br/>takeLoan / returnLoan]
    end
    RXO -->|匹配成功建立端点关联| WH
    RXO -->|匹配成功建立端点关联| RH
    MON -.->|状态回调通知应用层| DR
```

Fast DDS 的去中心化实时通信依赖三条核心不变量：
1. **PDP/EDP 对称发现与 RxO 契约匹配**：发布端与订阅端谁先启动都能在同域内通过 PDP/EDP 完成双向发现，且必须同时满足 `domain_id`、`topic_name`、`type_name`、`partition` 交集以及 RxO（Request vs. Offered）QoS 兼容性；任意一项不匹配都必须在建连阶段拒绝，绝不静默误投。
2. **有界历史缓存与显式拷贝/借用成本**：`WriterHistory` / `ReaderHistory` 通过 `KeepLast(depth)` 或 `KeepAll + max_samples` 严格约束内存上界；同机传输从 `UDP Loopback`（4 次拷贝）演进到 `SHM`（2 次拷贝）再到 `Data-Sharing` 固定槽位池（0 次载荷拷贝），代价是必须用引用计数和借用归还（Loan & Return）显式管理缓冲区生命周期。
3. **`Deadline` 与 `Liveliness` 正交监控**：`Deadline` 衡量“数据是否按期更新”，进程存活但停发数据时只触发 `DeadlineMissed`；`Liveliness` 衡量“实体是否还活着”，仅在相应租约（`Automatic` / `ManualByParticipant` / `ManualByTopic`）超时未续约时触发 `LivelinessChanged` 与 `LivelinessLost`。

## 按七个问题读源码与实验

| 单元 | 读完/跑完能解释什么 | 代码与上游源码入口 |
|---|---|---|
| Day 50 · DDS 实体、Topic 与发现 | 发布端先启动与订阅端先启动如何得到对称匹配？`domain_id`、`topic_name`、`type_name` 与 `partition` 各自在何时阻止匹配？对端退出如何触发解配？ | [code/](day-050-dds-discovery/code) · [PDP.cpp](https://github.com/eProsima/Fast-DDS/blob/v3.6.3/src/cpp/rtps/builtin/discovery/participant/PDP.cpp) · [EDPSimple.cpp](https://github.com/eProsima/Fast-DDS/blob/v3.6.3/src/cpp/rtps/builtin/discovery/endpoint/EDPSimple.cpp) · [EDP.cpp](https://github.com/eProsima/Fast-DDS/blob/v3.6.3/src/cpp/rtps/builtin/discovery/endpoint/EDP.cpp) |
| Day 51 · QoS 兼容与可靠性 | RxO 兼容性矩阵为何允许 `Reliable -> BestEffort` 却拒绝 `BestEffort -> Reliable`？丢包场景下 `HEARTBEAT/ACKNACK` 如何修复 `Reliable` 缺口？`TransientLocal` 如何服务晚加入订阅端？ | [code/](day-051-qos-reliability/code) · [QosPolicies.hpp](https://github.com/eProsima/Fast-DDS/blob/v3.6.3/include/fastdds/dds/core/policy/QosPolicies.hpp) · [StatefulWriter.cpp](https://github.com/eProsima/Fast-DDS/blob/v3.6.3/src/cpp/rtps/writer/StatefulWriter.cpp) · [StatefulReader.cpp](https://github.com/eProsima/Fast-DDS/blob/v3.6.3/src/cpp/rtps/reader/StatefulReader.cpp) · [StatelessWriter.cpp](https://github.com/eProsima/Fast-DDS/blob/v3.6.3/src/cpp/rtps/writer/StatelessWriter.cpp) |
| Day 52 · Writer history 与 Reader 缓存 | `KeepLast(depth)` 如何淘汰最旧样本？`KeepAll + max_samples` 如何在慢订阅端未确认时阻断写入？Reader 侧 `read` 与 `take` 对缓存释放有何区别？ | [code/](day-052-dds-history/code) · [WriterHistory.cpp](https://github.com/eProsima/Fast-DDS/blob/v3.6.3/src/cpp/rtps/history/WriterHistory.cpp) · [ReaderHistory.cpp](https://github.com/eProsima/Fast-DDS/blob/v3.6.3/src/cpp/rtps/history/ReaderHistory.cpp) |
| Day 53 · Shared Memory 与 Data-sharing | 同机传输在 `UDP Loopback`、`SHM` 与 `Data-Sharing` 下各自发生多少次载荷拷贝？为什么 `Data-Sharing` 能让多个订阅端看到与写入端完全相同的样本地址？ | [code/](day-053-shared-memory-delivery/code) · [SharedMemTransport.cpp](https://github.com/eProsima/Fast-DDS/blob/v3.6.3/src/cpp/rtps/transport/shared_mem/SharedMemTransport.cpp) · [DataSharingPayloadPool.cpp](https://github.com/eProsima/Fast-DDS/blob/v3.6.3/src/cpp/rtps/DataSharing/DataSharingPayloadPool.cpp) |
| Day 54 · Loaned samples 与归还 | 共享槽位如何经历 `Free -> WriterLoaned -> ReaderLoaned(refcount)` 再安全回收？慢读端延迟归还如何耗尽池并形成背压？`discardLoan` 与重复归还如何保护内存安全？ | [code/](day-054-loaned-samples/code) · [DataWriterImpl.cpp](https://github.com/eProsima/Fast-DDS/blob/v3.6.3/src/cpp/fastdds/publisher/DataWriterImpl.cpp) · [DataReaderImpl.cpp](https://github.com/eProsima/Fast-DDS/blob/v3.6.3/src/cpp/fastdds/subscriber/DataReaderImpl.cpp) · [WriterPool.hpp](https://github.com/eProsima/Fast-DDS/blob/v3.6.3/src/cpp/rtps/DataSharing/WriterPool.hpp) · [ReaderPool.hpp](https://github.com/eProsima/Fast-DDS/blob/v3.6.3/src/cpp/rtps/DataSharing/ReaderPool.hpp) |
| Day 55 · Deadline 与 Liveliness | 停发数据但心跳不断时为何只触发 `DeadlineMissed`？进程终止时两种通知按什么先后触发？`ManualByTopic` 为何不能靠 Participant 心跳续租？ | [code/](day-055-deadline-liveliness/code) · [LivelinessManager.cpp](https://github.com/eProsima/Fast-DDS/blob/v3.6.3/src/cpp/rtps/writer/LivelinessManager.cpp) · [DataWriterImpl.cpp](https://github.com/eProsima/Fast-DDS/blob/v3.6.3/src/cpp/fastdds/publisher/DataWriterImpl.cpp) · [DataReaderImpl.cpp](https://github.com/eProsima/Fast-DDS/blob/v3.6.3/src/cpp/fastdds/subscriber/DataReaderImpl.cpp) |
| Day 56 · 周复盘：本机实时数据通道 | 如何组合去中心化发现、RxO 匹配隔离、零拷贝共享借用池与 `Deadline/Liveliness` 看门狗，在慢读端与发布端退出注入下保证内存安全与清晰的状态观测？ | [code/](day-056-realtime-data-lab/code) · [每日实验与验收](../ROADMAP.md#w8--fast-dds) |

## 在 Linux 或 WSL2 对照上游源码

```bash
(
  set -e
  fdds_tmp=$(mktemp -d)
  trap 'rm -rf -- "$fdds_tmp"' EXIT
  git clone --depth 1 --branch v3.6.3 https://github.com/eProsima/Fast-DDS.git "$fdds_tmp/fdds"
  rg -n "assign_remote_endpoints|on_heartbeat|loan_sample|assert_liveliness" \
    "$fdds_tmp/fdds/src/cpp/rtps/builtin/discovery/endpoint/EDP.cpp" \
    "$fdds_tmp/fdds/src/cpp/rtps/reader/StatefulReader.cpp" \
    "$fdds_tmp/fdds/src/cpp/fastdds/publisher/DataWriterImpl.cpp" \
    "$fdds_tmp/fdds/src/cpp/rtps/writer/LivelinessManager.cpp"
)
```

## 周复盘验收

- **发现与 QoS 隔离。** 验证任意启动顺序均可对称匹配；不兼容的 QoS 订阅端被明确拒绝且收不到样本，兼容订阅端正常接收零拷贝数据（`payload_copies == 0` 且指针一致）。
- **零拷贝池与背压。** 慢读端占满共享槽位时，写入端申请 loan 显式返回耗尽且绝不覆盖仍在借用中的槽位；归还后立即恢复投递，无泄漏或重复归还风险。
- **故障语义区分。** 停发数据阶段仅上报 `DeadlineMissed` 且 `liveliness_alive == 1`；发布端退出后 `LivelinessChanged` 将 `alive` 降为 `0`、`not_alive` 升为 `1` 并完成解配。

可直接进入 [Day 50 · DDS 实体、Topic 与发现](day-050-dds-discovery/code) 开始运行本周实验。 [Step 2 路线图](../ROADMAP.md#w8--fast-dds)
