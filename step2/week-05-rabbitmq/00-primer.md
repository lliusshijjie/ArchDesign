---
week: 5
theme: "RabbitMQ 路由、确认语义与 Quorum 队列"
days: "29–35"
status: ready
---

# Week 05 入门 · RabbitMQ 路由、确认语义与 Quorum 队列

从一条订单事件投递链路开始。订单服务把 `order.eu.created` 和 `payment.us.failed` 发布到 `direct` / `topic` Exchange，开启 Publisher Confirm 等待 Broker 落盘并获得 Quorum Queue 多数派副本确认；下游两个速度不同的消费者带着 `prefetch` 配额拉取消息并手动 `ACK`，其中一个消费者写完数据库但在发 `ACK` 前突然崩溃，另一条毒丸消息反复失败触发 `delivery-limit` 被隔离到死信队列（DLX）。本周沿着这条主线，拆清 RabbitMQ 在发布、存储复制与消费确认三段边界上各自到底承诺了什么、没有承诺什么。

阅读固定参考 RabbitMQ [`v4.1.0`](https://github.com/rabbitmq/rabbitmq-server/releases/tag/v4.1.0)。上游核心采用 Erlang/OTP 编写（位于 `deps/rabbit/src/`），本周配套的 7 个实验全部采用自包含的 C++20 工程实现，在 Linux 或 WSL2 上直接用 `cmake` + `ctest` 运行，**无需启动外部 Erlang 节点或 RabbitMQ 容器**。进入本章前，可以把 Week 04 gRPC 的“点对点瞬时流与请求提交边界”与 Week 05 RabbitMQ 的“路由解耦 + 持久化队列状态机 + 至少一次投递与消费端幂等”对照着看。 [RabbitMQ v4.1.0](https://github.com/rabbitmq/rabbitmq-server/releases/tag/v4.1.0) · [Week 04 · gRPC 导读](../week-04-grpc/00-primer.md)

## 先画一条消息从发布到确认与死信的三段承诺边界

```mermaid
flowchart LR
    subgraph 发布与路由["1. 发布与路由 · Exchange / Confirm"]
        P[Publisher<br/>seq_no 跟踪] -->|mandatory + routing_key| E[Exchange<br/>direct / topic 匹配]
        E -->|未路由且 mandatory| R[basic.return 退回<br/>或 Alternate Exchange]
        E -->|命中绑定去重| Q
        Q -.->|多数派落盘后| C[Publisher Confirm<br/>basic.ack / basic.nack]
    end
    subgraph 存储与复制["2. 存储与副本 · Quorum Queue (Raft)"]
        Q[Quorum Leader<br/>rabbit_fifo 状态机] <-->|AppendEntries 多数派提交| F[Follower 副本集群]
    end
    subgraph 消费与隔离["3. 消费、流控与死信 · QoS / ACK / DLX"]
        Q -->|受 prefetch 额度约束| W[Consumer<br/>处理 + 幂等落库]
        W -->|basic.ack| Q
        W -.->|断连未 ACK| RD[重投 redelivered=true<br/>x-delivery-count++]
        RD -->|超 delivery-limit / nack(requeue=false)| DLX[Dead-Letter Exchange<br/>追加 x-death 头 -> DLQ]
    end
```

RabbitMQ 的可靠性不是由单点“魔法开关”保证，而是由三段独立契约拼起来的：
1. **发布段**：Exchange 路由只负责按绑定表分发（未命中时默认静默丢弃，除非开启 `mandatory` 或 Alternate Exchange）；开启 Publisher Confirm 后，只有收到 `basic.ack(delivery_tag)` 才意味着消息已被目标队列接管落盘，连接在收到 confirm 前中断则处于**未知态（in-doubt）**，发布端重发必然带来潜在重复。
2. **存储段**：Quorum Queue 基于 Raft（`ra` + `rabbit_fifo`）把入队、投递与 ACK 状态复制到多数派节点；单个 Leader 崩溃时只要剩余节点仍占多数派就能自动选举恢复且不丢已确认消息，而一旦丢失多数派则必须拒绝写入与确认（宁可不可用也不脑裂丢数据）。
3. **消费段**：`prefetch` 限制单消费者或单通道上的未确认在途上限，防止慢消费者囤积消息或撑爆内存；消费者在写库后、发 `ACK` 前崩溃会触发重投（`redelivered=true`），反复失败的毒丸消息则靠 `delivery-limit` 与 DLX 隔离，确保健康消息继续推进。

## 按七个问题读源码与实验

| 单元 | 读完/跑完能解释什么 | 代码与上游源码入口 |
|---|---|---|
| Day 29 · Exchange、binding 与队列路由 | `direct` 精确匹配与 `topic` 通配符（`*` / `#`）如何路由？多条 binding 命中同一队列时为什么只投递一次？未路由消息如何靠 `mandatory` 与 Alternate Exchange 兜底？ | [code/](day-029-exchange-routing/code) · [rabbit_exchange.erl](https://github.com/rabbitmq/rabbitmq-server/blob/v4.1.0/deps/rabbit/src/rabbit_exchange.erl) · [rabbit_exchange_type_topic.erl](https://github.com/rabbitmq/rabbitmq-server/blob/v4.1.0/deps/rabbit/src/rabbit_exchange_type_topic.erl) · [rabbit_router.erl](https://github.com/rabbitmq/rabbitmq-server/blob/v4.1.0/deps/rabbit/src/rabbit_router.erl) |
| Day 30 · Publisher confirm | `confirm.select` 后单调递增的 `publish_seq_no` 如何与批量 `ack(multiple)`、`nack` 和 `basic.return` 排序？连接在 confirm 到达前中断时，哪些消息必须视为未知态重发？ | [code/](day-030-publisher-confirms/code) · [rabbit_channel.erl](https://github.com/rabbitmq/rabbitmq-server/blob/v4.1.0/deps/rabbit/src/rabbit_channel.erl) |
| Day 31 · Consumer ACK 与重投 | 自动 ACK（at-most-once）与手动 ACK（at-least-once）在崩溃时有何差异？处理结果已写入业务库但 ACK 尚未发出时断连，重投消息（`redelivered=true`）为何必须依赖消费端幂等去重？ | [code/](day-031-consumer-ack-redelivery/code) · [rabbit_channel.erl](https://github.com/rabbitmq/rabbitmq-server/blob/v4.1.0/deps/rabbit/src/rabbit_channel.erl) · [rabbit_fifo.erl](https://github.com/rabbitmq/rabbitmq-server/blob/v4.1.0/deps/rabbit/src/rabbit_fifo.erl) |
| Day 32 · Prefetch 与未确认额度 | `basic.qos(prefetch_count)` 为 `0`（无界）、`1` 与 `N` 时，快慢消费者之间的负载分配和内存占用如何变化？per-consumer 与 per-channel（`global=true`）配额有何区别？ | [code/](day-032-prefetch-and-backpressure/code) · [rabbit_limiter.erl](https://github.com/rabbitmq/rabbitmq-server/blob/v4.1.0/deps/rabbit/src/rabbit_limiter.erl) · [rabbit_channel.erl](https://github.com/rabbitmq/rabbitmq-server/blob/v4.1.0/deps/rabbit/src/rabbit_channel.erl) |
| Day 33 · Quorum queue 与副本确认 | 3 节点 Quorum Queue 如何把入队与 ACK 复制到多数派才回 confirm？Leader 宕机后如何切主不丢已确认消息？丢失多数派（仅剩 1/3）时为什么拒绝写入与确认？ | [code/](day-033-quorum-queue/code) · [rabbit_quorum_queue.erl](https://github.com/rabbitmq/rabbitmq-server/blob/v4.1.0/deps/rabbit/src/rabbit_quorum_queue.erl) · [rabbit_fifo.erl](https://github.com/rabbitmq/rabbitmq-server/blob/v4.1.0/deps/rabbit/src/rabbit_fifo.erl) |
| Day 34 · 死信与投递次数限制 | 毒丸消息反复 `nack(requeue=true)` 为什么会卡死队列？`x-delivery-limit` 与 `x-dead-letter-exchange` 如何协作把毒丸转入 DLQ、追加 `x-death` 历史并放行正常消息？ | [code/](day-034-dead-lettering/code) · [rabbit_dead_letter.erl](https://github.com/rabbitmq/rabbitmq-server/blob/v4.1.0/deps/rabbit/src/rabbit_dead_letter.erl) · [rabbit_fifo.erl](https://github.com/rabbitmq/rabbitmq-server/blob/v4.1.0/deps/rabbit/src/rabbit_fifo.erl) |
| Day 35 · 周复盘：可恢复的消息处理链路 | 如何组合路由、Publisher Confirm、Quorum 多数派、Prefetch、手动 ACK、DLX 与消费端幂等账本，在发布端失联和消费端崩溃并发注入下做到零丢失、零重复记账且毒丸可隔离？ | [code/](day-035-reliable-delivery-lab/code) · [每日实验与验收](../ROADMAP.md#w5--rabbitmq) |

## 在 Linux 或 WSL2 对照上游源码

若想在本地同步检索 `v4.1.0` 上游 Erlang 模块符号，可在临时目录浅克隆后检索（退出自动清理）：

```bash
(
  set -e
  rmq_tmp=$(mktemp -d)
  trap 'rm -rf -- "$rmq_tmp"' EXIT
  git clone --depth 1 --branch v4.1.0 https://github.com/rabbitmq/rabbitmq-server.git "$rmq_tmp/rmq"
  rg -n "route\(|confirm|handle_ack|delivery_limit|dead_letter" \
    "$rmq_tmp/rmq/deps/rabbit/src/rabbit_exchange_type_topic.erl" \
    "$rmq_tmp/rmq/deps/rabbit/src/rabbit_channel.erl" \
    "$rmq_tmp/rmq/deps/rabbit/src/rabbit_fifo.erl" \
    "$rmq_tmp/rmq/deps/rabbit/src/rabbit_dead_letter.erl"
)
```

## 周复盘验收

- **发布与副本边界。** 注入发布端收到 Confirm 前断连（in-doubt 重发）与 Quorum Leader 切主/失多数派，验证已确认消息零丢失、未达多数派绝不假确认。
- **消费背压与幂等收口。** 注入慢消费者（`prefetch` 限额保护）与“写业务结果后、发 ACK 前崩溃”，验证队列按预期重投且业务幂等表拦截重复副作用，最终账户/订单余额精确一致。
- **毒丸隔离与可观测性。** 注入永久失败的毒丸消息，验证达到 `delivery-limit` 后带 `x-death` 路由进 DLQ，同时同队列上的正常消息全部顺利完成。

可直接进入 [Day 29 · Exchange、binding 与队列路由](day-029-exchange-routing/code) 开始运行本周实验。 [Step 2 路线图](../ROADMAP.md#w5--rabbitmq)
