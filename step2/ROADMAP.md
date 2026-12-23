# Step 2 · 56 天中间件与网络库源码路线图

每天 19:00（Asia/Shanghai）推进一个单元。每周一个项目，先读 `00-primer.md`，最后一天用小系统或一组实验复盘。`✅` 表示课文和实验已验证交付，`—` 表示待交付。

| 周 | 项目 | 周目录 | 核心问题 |
|---|---|---|---|
| 01 | [Qdrant](https://github.com/qdrant/qdrant) · Rust | [week-01-qdrant](week-01-qdrant/00-primer.md) | 如何共同控制向量检索的召回率、查询延迟和过滤范围？ |
| 02 | [Muduo](https://github.com/chenshuo/muduo/tree/v2.0.2) · C++ | [week-02-muduo](week-02-muduo/00-primer.md) | Linux 多线程 TCP 服务如何分派事件、限制积压并安全清理连接？ |
| 03 | [NGINX](https://github.com/nginx/nginx) · C | [week-03-nginx](week-03-nginx/00-primer.md) | 长时间运行的代理怎样管理请求、连接和配置？ |
| 04 | [gRPC](https://github.com/grpc/grpc) · C++ | [week-04-grpc](week-04-grpc/00-primer.md) | 如何把跨进程消息交换封装成有生命周期的调用？ |
| 05 | [RabbitMQ](https://github.com/rabbitmq/rabbitmq-server) · Erlang | [week-05-rabbitmq](week-05-rabbitmq/00-primer.md) | 发布、存储和消费分别承诺了什么？ |
| 06 | [Envoy](https://github.com/envoyproxy/envoy) · C++ | [week-06-envoy](week-06-envoy/00-primer.md) | 控制面的配置如何安全地改变数据面的转发行为？ |
| 07 | [Apache Flink](https://github.com/apache/flink) · Java | [week-07-flink](week-07-flink/00-primer.md) | 无界数据上的计算如何管理时间、状态和恢复？ |
| 08 | [Fast DDS](https://github.com/eProsima/Fast-DDS) · C++ | [week-08-fast-dds](week-08-fast-dds/00-primer.md) | 去中心化的实时通信如何发现对端并约束投递成本？ |

目录名按 `day-NNN-<主题路径>` 创建，按表格顺序取第一个 `—`。当周首课连同周导读交付。

## W1 · Qdrant

| Day | 专题 | 主题路径 | 实验或验收问题 | 状态 |
|---|---|---|---|---|
| 01 | [精确 Top-K 与 Recall@K](week-01-qdrant/day-001-exact-top-k/README.md) | `exact-top-k` | 对照全排序和有界堆，测候选漏失与过滤顺序对召回率的影响 | ✅ |
| 02 | [HNSW 的层级和图搜索](week-01-qdrant/day-002-hnsw-graph-search/README.md) | `hnsw-graph-search` | 对照上层定位、底层绕路和删边断连，验证队列与评分次数 | ✅ |
| 03 | [HNSW 参数与查询预算](week-01-qdrant/day-003-hnsw-search-budget/README.md) | `hnsw-search-budget` | 固定图扫描七档 `hnsw_ef`，对照分组召回、平均与 p95 评分次数 | ✅ |
| 04 | [Payload 过滤与搜索策略](week-01-qdrant/day-004-payload-filtering/README.md) | `payload-filtering` | 对照基数区间选路、Top-K 截断漏失和过滤后图的连通性 | ✅ |
| 05 | [量化与重排](week-01-qdrant/day-005-quantization-rescore/README.md) | `quantization-rescore` | 对照候选覆盖、原始重排和校准饱和，量化评分与原始评分分别计数 | ✅ |
| 06 | [Segment 与索引生命周期](week-01-qdrant/day-006-segment-lifecycle/README.md) | `segment-lifecycle` | 验证晚到写入和删除、重复版本排名、取消与重试 | ✅ |
| 07 | [周复盘：可测量的向量搜索](week-01-qdrant/day-007-vector-search-lab/README.md) | `vector-search-lab` | 从查询入口追到段内选路与合并，组合精确基线、图索引和过滤，定位两类召回退化 | ✅ |

## W2 · Muduo

| Day | 专题 | 主题路径 | 实验或验收问题 | 状态 |
|---|---|---|---|---|
| 08 | [从 TCP 回显追 Reactor](week-02-muduo/day-008-reactor-echo/README.md) | `reactor-echo` | 从 `epoll_wait` 追到业务回调，对照空闲连接与收到数据后的事件 | ✅ |
| 09 | [从 accept 到 one loop per thread](week-02-muduo/day-009-accept-and-io-loops/README.md) | `accept-and-io-loops` | 比较 0 与 2 个 I/O 线程，记录 accept、连接注册和收包回调的线程 | ✅ |
| 10 | [输入 Buffer 与 TCP 消息分帧](week-02-muduo/day-010-buffer-and-framing/README.md) | `buffer-and-framing` | 喂入拆开的帧头、拆开的负载与连续多帧，验证解析顺序和未读字节 | ✅ |
| 11 | [非阻塞发送、写缓冲与背压](week-02-muduo/day-011-write-buffer-backpressure/README.md) | `write-buffer-backpressure` | 固定发送负载，对照正常读与慢读，记录短写、缓冲峰值和高水位回调 | ✅ |
| 12 | [跨线程投递、eventfd 与定时器](week-02-muduo/day-012-eventfd-and-timers/README.md) | `eventfd-and-timers` | 对照同线程与跨线程投递，阻塞一个回调，观察唤醒、任务顺序和定时器延迟 | ✅ |
| 13 | [半关闭与连接生命周期](week-02-muduo/day-013-tcp-connection-lifecycle/README.md) | `tcp-connection-lifecycle` | 对照主动 `shutdown()`、对端 EOF 和待执行任务，核对写端关闭、连接摘除与对象销毁顺序 | ✅ |
| 14 | [**周复盘**：有界的多线程 TCP 回显服务](week-02-muduo/day-014-framed-echo-lab/README.md) | `framed-echo-lab` | 组合连接归属、分帧和写入上限，对照正常读、慢读与中途断连，验证健康连接仍可回显 | ✅ |

## W3 · NGINX

| Day | 专题 | 主题路径 | 实验或验收问题 | 状态 |
|---|---|---|---|---|
| 15 | [Master、worker 与配置重载](week-03-nginx/day-015-graceful-reload/README.md) | `graceful-reload` | 同时观察慢请求、新请求和两代 worker | ✅ |
| 16 | [HTTP phase 与请求恢复](week-03-nginx/day-016-http-phase-engine/README.md) | `http-phase-engine` | 画出 handler 让出执行和异步恢复的位置 | ✅ |
| 17 | [请求内存池与清理](week-03-nginx/day-017-request-memory-pool/README.md) | `request-memory-pool` | 跟踪短生命周期对象和外部资源的清理顺序 | ✅ |
| 18 | [Upstream 连接和代理状态机](week-03-nginx/day-018-upstream-proxy/README.md) | `upstream-proxy` | 连接拒绝与读取超时时，分别在哪层结束请求 | ✅ |
| 19 | [缓冲、临时文件与慢客户端](week-03-nginx/day-019-proxy-buffering/README.md) | `proxy-buffering` | 固定上游响应，改变下游读取速度和缓冲上限 | ✅ |
| 20 | [响应过滤器链](week-03-nginx/day-020-response-filter-chain/README.md) | `response-filter-chain` | 比较两种过滤顺序对响应头和数据块的影响 | ✅ |
| 21 | [**周复盘**：可重载反向代理](week-03-nginx/day-021-proxy-lifecycle-lab/README.md) | `proxy-lifecycle-lab` | 注入错误配置和慢客户端，验证旧连接与新请求的边界 | ✅ |

## W4 · gRPC

| Day | 专题 | 主题路径 | 实验或验收问题 | 状态 |
|---|---|---|---|---|
| 22 | [Proto 接口与消息成帧](week-04-grpc/day-022-proto-and-framing/README.md) | `proto-and-framing` | 对照消息、长度前缀和 HTTP/2 DATA 帧的边界 | ✅ |
| 23 | [双向流与 callback reactor](week-04-grpc/day-023-bidi-reactor/README.md) | `bidi-reactor` | 从 `StartRead` 追到 `OnDone` 并标记消息所有权 | ✅ |
| 24 | [半关闭与最终状态](week-04-grpc/day-024-half-close-and-status/README.md) | `half-close-and-status` | 客户端停止写入后仍读取响应，并检查最终状态 | ✅ |
| 25 | [Deadline 与取消传播](week-04-grpc/day-025-deadline-cancellation/README.md) | `deadline-cancellation` | 注入慢下游，观察时间预算和清理发生的时点 | ✅ |
| 26 | [HTTP/2 流量控制](week-04-grpc/day-026-stream-flow-control/README.md) | `stream-flow-control` | 放慢读端，观察写入进度及缓冲限制 | ✅ |
| 27 | [重试与请求提交边界](week-04-grpc/day-027-retry-commit-boundary/README.md) | `retry-commit-boundary` | 对照收到响应头前后失败时的重试行为 | ✅ |
| 28 | [**周复盘**：有预算的双向 RPC](week-04-grpc/day-028-streaming-rpc-lab/README.md) | `streaming-rpc-lab` | 组合半关闭、流控和 deadline，注入取消与慢读 | ✅ |

## W5 · RabbitMQ

| Day | 专题 | 主题路径 | 实验或验收问题 | 状态 |
|---|---|---|---|---|
| 29 | [Exchange、binding 与队列路由](week-05-rabbitmq/day-029-exchange-routing/code) | `exchange-routing` | 对照 direct 和 topic 的命中与未路由消息 | ✅ |
| 30 | [Publisher confirm](week-05-rabbitmq/day-030-publisher-confirms/code) | `publisher-confirms` | 记录发布、接收确认和连接中断时的事件顺序 | ✅ |
| 31 | [Consumer ACK 与重投](week-05-rabbitmq/day-031-consumer-ack-redelivery/code) | `consumer-ack-redelivery` | 在处理结果已写入、ACK 尚未发送时断开消费者 | ✅ |
| 32 | [Prefetch 与未确认额度](week-05-rabbitmq/day-032-prefetch-and-backpressure/code) | `prefetch-and-backpressure` | 改变 prefetch，观察慢消费者的在途上限和分发 | ✅ |
| 33 | [Quorum queue 与副本确认](week-05-rabbitmq/day-033-quorum-queue/code) | `quorum-queue` | 对照 leader 丢失和丢失多数派的行为 | ✅ |
| 34 | [死信与投递次数限制](week-05-rabbitmq/day-034-dead-lettering/code) | `dead-lettering` | 隔离反复失败的消息，验证正常消息仍可推进 | ✅ |
| 35 | [**周复盘**：可恢复的消息处理链路](week-05-rabbitmq/day-035-reliable-delivery-lab/code) | `reliable-delivery-lab` | 同时注入发布端失联和消费端崩溃，校验幂等 | ✅ |

## W6 · Envoy

| Day | 专题 | 主题路径 | 实验或验收问题 | 状态 |
|---|---|---|---|---|
| 36 | [Listener、Route、Cluster 与 Endpoint](week-06-envoy/day-036-proxy-resource-model/code) | `proxy-resource-model` | 用一条 HTTP 请求串起四类配置资源 | ✅ |
| 37 | [xDS 版本、nonce 与 ACK/NACK](week-06-envoy/day-037-xds-ack-nack/code) | `xds-ack-nack` | 顺序发布有效、无效配置，检查代理保留的路由 | ✅ |
| 38 | [资源依赖与 warming](week-06-envoy/day-038-resource-warming/code) | `resource-warming` | 延后发送依赖资源，观察新配置何时接流量 | ✅ |
| 39 | [Endpoint 更新与负载均衡](week-06-envoy/day-039-endpoint-update/code) | `endpoint-update` | 移除一个端点，观察新连接和已有请求 | ✅ |
| 40 | [异常实例摘除](week-06-envoy/day-040-outlier-detection/code) | `outlier-detection` | 注入后端错误，观察探测窗口、摘除与恢复 | ✅ |
| 41 | [代理过载保护](week-06-envoy/day-041-overload-manager/code) | `overload-manager` | 改变资源压力，验证拒绝的位置和观测信号 | ✅ |
| 42 | [**周复盘**：动态路由与配置回退](week-06-envoy/day-042-dynamic-routing-lab/code) | `dynamic-routing-lab` | 注入坏配置和后端故障，验证更新隔离与恢复 | ✅ |

## W7 · Apache Flink

| Day | 专题 | 主题路径 | 实验或验收问题 | 状态 |
|---|---|---|---|---|
| 43 | [流图、分区与算子链](week-07-flink/day-043-stream-graph/code) | `stream-graph` | 跟踪相同 key 的事件落到哪个子任务 | ✅ |
| 44 | [事件时间与 watermark](week-07-flink/day-044-event-time-watermark/code) | `event-time-watermark` | 依次输入乱序、迟到事件，判断窗口何时输出 | ✅ |
| 45 | [Keyed State 与定时器](week-07-flink/day-045-keyed-state-timers/code) | `keyed-state-timers` | 比较两个 key 之间的状态隔离及定时器触发 | ✅ |
| 46 | [多输入 Barrier 与 checkpoint](week-07-flink/day-046-checkpoint-barriers/code) | `checkpoint-barriers` | 让一路输入迟到，观察对齐条件和状态切面 | ✅ |
| 47 | [Unaligned checkpoint 与背压](week-07-flink/day-047-unaligned-checkpoint/code) | `unaligned-checkpoint` | 对照对齐耗时与保存的在途数据量 | ✅ |
| 48 | [恢复与端到端处理语义](week-07-flink/day-048-recovery-and-sink/code) | `recovery-and-sink` | 从快照恢复，区分算子状态与外部副作用 | ✅ |
| 49 | [**周复盘**：可恢复的窗口聚合](week-07-flink/day-049-stateful-window-lab/code) | `stateful-window-lab` | 组合乱序、状态与快照，注入慢输入和进程退出 | ✅ |

## W8 · Fast DDS

| Day | 专题 | 主题路径 | 实验或验收问题 | 状态 |
|---|---|---|---|---|
| 50 | [DDS 实体、Topic 与发现](week-08-fast-dds/day-050-dds-discovery/code) | `dds-discovery` | 分别从发布端、订阅端启动，记录匹配条件 | ✅ |
| 51 | [QoS 兼容与可靠性](week-08-fast-dds/day-051-qos-reliability/code) | `qos-reliability` | 对照可靠与尽力交付，观察不兼容配置 | ✅ |
| 52 | [Writer history 与 Reader 缓存](week-08-fast-dds/day-052-dds-history/code) | `dds-history` | 改变历史深度并减慢订阅端，检查保留的数据 | ✅ |
| 53 | [Shared Memory 与 Data-sharing](week-08-fast-dds/day-053-shared-memory-delivery/code) | `shared-memory-delivery` | 画出同机传输的样本路径，记录每次拷贝发生处 | ✅ |
| 54 | [Loaned samples 与归还](week-08-fast-dds/day-054-loaned-samples/code) | `loaned-samples` | 跟踪缓冲区生命周期，实验延迟归还的影响 | ✅ |
| 55 | [Deadline 与 Liveliness](week-08-fast-dds/day-055-deadline-liveliness/code) | `deadline-liveliness` | 停止发布与终止进程，观察两种状态通知 | ✅ |
| 56 | [**周复盘**：本机实时数据通道](week-08-fast-dds/day-056-realtime-data-lab/code) | `realtime-data-lab` | 组合发现、QoS 与共享数据，注入慢读和发布端退出 | ✅ |
