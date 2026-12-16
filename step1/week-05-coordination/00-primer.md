---
week: 5
theme: "协调、RPC 与韧性"
days: "29–35"
status: ready
---

# Week 05 入门：协调、RPC 与韧性

> 一句话：分布式系统里没有“大家一起点头”的魔法——只能靠**多数派、任期、日志、超时、重试和隔离**，在没有全局时钟、会丢包、会分区的情况下，做出“大多数时候、边界内正确”的决定。

## 0. 为什么先读这篇

Week 05 会连续出现这些词：

- Raft：term、RequestVote、AppendEntries、commit index、ReadIndex、snapshot、joint consensus；
- ZooKeeper/ZAB：session、ephemeral/sequential、watch、zxid、leader election；
- 服务发现与负载均衡：resolver、pick_first、round_robin、xDS、outlier detection；
- 限流与韧性：令牌桶、滑动窗口、超时、重试、熔断、舱壁、退避。

如果直接看源码，很容易把「多数派/任期/租约/幂等」当成一堆孤立算法。这篇用一条支付链路的例子，把它们串成一张图。

读完你应该能用自己的话解释：

1. 为什么“多数派”能容忍少数节点故障，却不能同时容忍网络分区双方都工作？
2. term/epoch/lease 这些“代际编号”如何防止旧 leader/旧请求破坏新状态？
3. 超时、重试、熔断、限流、隔离分别解决哪一层问题？为什么重试会放大故障？

## 1. 一句话直觉

> 分布式协调像一群人开会：**没有绝对准确的时钟，只能用“多数人同意 + 任期编号 + 会议纪要（日志）”做决定；有人掉线/迟到/说胡话时，靠超时和隔离把他排除，而不是等所有人永远一致。**

## 2. 一个贯穿本周的小例子

```text
支付系统有 3 个网关节点，需要选出一个 leader 来处理扣款：
  - 正常情况下，leader 接收请求、写日志、复制到多数派、提交；
  - leader 挂了/网络分区，另外两个节点要选新 leader；
  - 旧 leader 可能还活着，以为自己还是 leader，还可能收到客户端重试；
  - 服务发现要把请求路由到活着的节点；
  - 过载时，网关要限流/熔断/重试，不能把下游打死；
  - 某个节点卡住，不能占着 leader 位置不放（lease/session）。

问题：
  1. 3 个节点，2 个能工作，系统还能写吗？
  2. 网络分区后，两边都说自己是 leader，谁的数据算数？
  3. 旧 leader 的写入会不会覆盖新 leader 的日志？
  4. 客户端重试一次扣款，会不会扣两次？
  5. 下游超时，重试是帮忙还是害人？
```

## 3. 生活类比

| 系统里的东西 | 生活里的东西 | 为什么像 |
|---|---|---|
| quorum / majority | 会议过半数 | 少数派不能单独做决定 |
| term / epoch / zxid | 会议届数 | 旧届的决议不再有效 |
| RequestVote | 拉票/开会 | 候选人请求支持 |
| AppendEntries | 抄会议纪要 | leader 把日志复制给成员 |
| commit index | 已形成决议的条目 | 多数派同意后才生效 |
| leader lease | 主持人证 | 证件过期就得重新选 |
| session | 参会证 | 掉线后过期 |
| watch | 订阅通知 | 变化时提醒一次 |
| heartbeat | 点名 | 确认还活着 |
| timeout | 等太久先当掉线 | 不确定时的保守假设 |
| retry | 再问一次 | 可能重复 |
| circuit breaker | 保险丝 | 过载时快速失败 |
| bulkhead | 船舱隔板 | 故障隔离 |
| idempotency key | 报销单号 | 重复提交只报一次 |

## 4. 概念地图

```mermaid
flowchart LR
    C[Client] --> LB[Service discovery / LB]
    LB --> N1[Node 1]
    LB --> N2[Node 2]
    LB --> N3[Node 3]
    N1 <-->|RequestVote / AppendEntries| N2
    N2 <-->|RequestVote / AppendEntries| N3
    N1 <-->|RequestVote / AppendEntries| N3
    N1 --> R[(Replicated log)]
    N2 --> R
    N3 --> R
    N1 --> L[Leader lease / term]
    LB --> RL[Rate limit / retry / circuit breaker]
    RL --> N1
```

## 5. 术语翻译表

| 术语 | 先用一句人话解释 | 本周会在哪里出现 |
|---|---|---|
| term / epoch | 第几届领导 | Day 29、30、31 |
| quorum | 过半数的成员 | Day 29、30 |
| request vote | 候选人拉票 | Day 29 |
| append entries | 领导抄纪要 | Day 29 |
| commit index | 纪要已通过到第几条 | Day 29、30 |
| leader lease | 领导证的有效期 | Day 30、31 |
| snapshot | 纪要的压缩快照 | Day 30 |
| joint consensus | 换成员时的过渡共识 | Day 30 |
| zxid | ZooKeeper 的事务编号 | Day 31 |
| session | 临时节点/会话租约 | Day 31 |
| watch | 一次性变更通知 | Day 31 |
| resolver/pick | 客户端怎么找到节点 | Day 32 |
| rate limit | 令牌桶/滑动窗口 | Day 33 |
| circuit breaker | 故障时快速失败 | Day 34 |
| bulkhead | 隔离资源池 | Day 34 |
| idempotency | 重复请求只生效一次 | Day 29–35 |

## 6. 本周要回答的问题

1. Raft 如何用 term + quorum 选出 leader，并保证已提交日志不丢？
2. Raft 的 ReadIndex/leases/快照/成员变更如何扩展？
3. ZooKeeper 的 session/临时节点/watch 与 Raft 有什么相同/不同？
4. 服务发现/负载均衡如何避免把请求发给坏节点？
5. 限流、超时、重试、熔断、舱壁如何组合，避免重试风暴？
6. 如何在时钟偏移、网络分区、lease 过期时做故障注入，验证 fencing？

## 7. 两条阅读路线

**直觉轨道（基础不牢先走这条）**

- 只读：一句话直觉、支付例子、类比、概念图、术语表、每课模式卡片。
- 跳过：Raft 论文证明、etcd 源码、ZAB 状态机、xDS 协议细节。
- 目标：能画出「多数派选举 + 日志复制 + 提交 + 重试/限流」的图。

**源码轨道（第二遍）**

- Day 29：etcd `raft`：RequestVote、AppendEntries、log matching、commit；
- Day 30：ReadIndex、lease read、InstallSnapshot、joint consensus；
- Day 31：ZooKeeper `Zab`、session、ephemeral/sequential、watch；
- Day 32：gRPC resolver/picker、xDS、outlier detection；
- Day 33：Redis+Lua 令牌桶、滑动窗口；
- Day 34：Hystrix/Resilience4j 的超时/重试/熔断/舱壁；
- Day 35：把限流/熔断/超时/重试/降级组合成韧性网关。

## 8. 先记住这几句话

1. **多数派不能同时服务两个互不相通的多数派。** 网络分区时，少数派不能做决定。
2. **term/epoch 是 fencing token。** 旧 leader/旧请求必须被拒绝。
3. **日志先复制到多数派，再提交。** 提交意味着状态机可以应用。
4. **超时是故障检测，不是事实。** 被误判的节点可能还活着，必须用代际/租约隔离。
5. **重试会放大故障。** 必须配合超时、退避、抖动、熔断、幂等。
6. **会话/租约不是永久保证。** 时钟偏移、GC 停顿、网络分区都可能让租约过期。

## 9. 常见误解

| 容易误解 | 更准确的理解 |
|---|---|
| 3 节点可以容忍 2 个故障 | 只能容忍 1 个；多数派是 2 |
| 网络分区后两边都能写 | 只有多数派能提交；少数派等待/失败 |
| 旧 leader 会立刻停 | 它可能不知道，需要 term/lease/fencing 拒绝其请求 |
| Raft 只保证选主 | 还要日志复制、提交、快照、成员变更 |
| 超时就是节点死了 | 超时只是怀疑；节点可能只是慢/GC/分区 |
| 重试一定能提高成功率 | 过载时重试会放大，需要预算/退避/熔断 |
| watch 会一直通知 | ZooKeeper watch 是一次性的，要重新注册 |
| session 过期就绝对安全 | 时钟偏移/GC 可能造成误判，业务要 fencing |

## 10. 本周实验与不变量

- **实验**：3 节点 Raft 选举 + 日志复制；网络分区、leader 崩溃、旧 term、日志冲突、重试风暴。
- **不变量**：
  1. 一个 term 最多一个 leader；
  2. 已提交日志不会被覆盖；
  3. 只有多数派能提交；
  4. 旧 term 的请求被拒绝；
  5. 重试/重复请求由幂等/fencing 收敛。
- **失败注入**：丢包、延迟、分区、节点重启、超时、重复请求、下游慢。

## 11. 下一步

从 **Day 29 · Raft 选举与日志复制** 开始。

第一遍只读「term/quorum/日志匹配/提交规则」，不要一开始啃完整 Raft 论文证明。
