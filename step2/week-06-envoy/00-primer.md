---
week: 6
theme: "Envoy 动态配置、xDS 与数据面韧性"
days: "36–42"
status: ready
---

# Week 06 入门 · Envoy 动态配置、xDS 与数据面韧性

从一条经由动态代理转发的 HTTP 请求开始。客户端连入 `Listener(0.0.0.0:8080)`，匹配 `Route(/api/orders)` 指向 `Cluster(orders_service)`，再经负载均衡从 `Endpoint` 集合挑出健康后端。就在流量平稳运行期间，控制面先后下发了合法新路由、引用了尚未到达依赖资源的新 `Listener`、一份语法/语义非法的坏配置；紧接着一台后端实例开始连续返回 `503`，同时代理自身内存压力逼近阈值。本周沿着这条主线，拆清 Envoy 如何让控制面的变更**原子、可校验、可回退、可隔离**地作用于数据面转发行为。

阅读固定参考 Envoy [`v1.33.0`](https://github.com/envoyproxy/envoy/releases/tag/v1.33.0)。上游采用 C++ 编写，本周配套的 7 个实验全部采用自包含的 C++20 工程实现（复杂类均按独立 `.hpp` / `.cpp` 拆分，便于对照阅读），在 Linux 或 WSL2 上直接用 `cmake` + `ctest` 运行，**无需构建庞大的 Envoy/Bazel 工程**。进入本章前，可以把 Week 03 NGINX 的“本地静态配置 + `master/worker` 多进程 reload”与 Week 06 Envoy 的“单进程动态 xDS 订阅 + Warming 原子切换 + 主动/被动摘除与过载保护”对照着看。 [Envoy v1.33.0](https://github.com/envoyproxy/envoy/releases/tag/v1.33.0) · [Week 03 · NGINX 导读](../week-03-nginx/00-primer.md)

## 先画一条控制面配置到数据面转发的双平面主线

```mermaid
flowchart LR
    subgraph 控制面["控制面 · xDS 动态下发"]
        CP[xDS Control Plane<br/>version_info / nonce] -->|DiscoveryResponse| SUB[xDS Subscription<br/>校验 + ACK / NACK]
        SUB -->|保留最后已知良好配置| WARM[Warming Manager<br/>等待 RDS / CDS / EDS 依赖]
    end
    subgraph 数据面["数据面 · 四层资源转发与保护"]
        OVL[Overload Manager<br/>Shrink / Reject New] --> L[Listener · LDS]
        L --> R[Route · RDS]
        R --> C[Cluster · CDS]
        C --> LB[Load Balancer & Endpoint · EDS<br/>排空 Drain / 权重]
        LB --> OD[Outlier Detection<br/>连续 5xx 摘除 / 恢复]
    end
    WARM -->|依赖就绪后原子激活| L
    WARM -->|依赖就绪后原子激活| R
    WARM -->|依赖就绪后原子激活| C
    WARM -->|原子替换健康快照| LB
```

Envoy 的稳定更新依赖三条核心不变量：
1. **资源解耦与最后已知良好配置（Last Known Good, LKG）**：控制面通过 `version_info` 与 `nonce` 协议交互；收到无效配置时回发 `NACK(error_detail)` 且**保留上一版有效快照**，绝不因坏更新打挂在线转发。
2. **依赖完备后才接流量（Warming）**：新 `Listener` 或 `Cluster` 在其依赖的 `RouteConfiguration` 或 `ClusterLoadAssignment(EDS)` 尚未就绪前停留在 `warming` 集合，不替换旧 `active` 版本；依赖齐备瞬间一次性原子切换。
3. **运行时韧性自治**：控制面之外，数据面依靠优雅排空（drain）摘除下线端点、依靠 `Outlier Detection` 被动摘除连续异常实例（同时受 `max_ejection_percent` 防止全军覆没）、依靠 `Overload Manager` 在高资源压力下分层削峰（先禁 Keep-Alive 再拒新请求），避免整机雪崩。

## 按七个问题读源码与实验

| 单元 | 读完/跑完能解释什么 | 代码与上游源码入口 |
|---|---|---|
| Day 36 · Listener、Route、Cluster 与 Endpoint | 一条 HTTP 请求如何依次穿过 `Listener -> Route -> Cluster -> Endpoint`？虚拟主机域名匹配、最长前缀/精确匹配与权重选择怎样衔接？ | [code/](day-036-proxy-resource-model/code) · [listener_manager_impl.cc](https://github.com/envoyproxy/envoy/blob/v1.33.0/source/extensions/listener_managers/listener_manager/listener_manager_impl.cc) · [rds_impl.cc](https://github.com/envoyproxy/envoy/blob/v1.33.0/source/common/router/rds_impl.cc) · [cluster_manager_impl.cc](https://github.com/envoyproxy/envoy/blob/v1.33.0/source/common/upstream/cluster_manager_impl.cc) |
| Day 37 · xDS 版本、nonce 与 ACK/NACK | `DiscoveryRequest/Response` 中 `version_info` 与 `nonce` 各管什么？为什么 `NACK` 时要回传新 `nonce` 却保留旧 `version_info`？过期 `nonce` 响应为何必须丢弃？ | [code/](day-037-xds-ack-nack/code) · [grpc_subscription_impl.cc](https://github.com/envoyproxy/envoy/blob/v1.33.0/source/extensions/config_subscription/grpc/grpc_subscription_impl.cc) |
| Day 38 · 资源依赖与 warming | `LDS` 引用了未到达的 `RDS` 或 `CDS` 依赖尚未到达的 `EDS` 时，新资源为什么停在 `warming`？依赖到达与等待超时分别如何推进或保留旧 `active` 版本？ | [code/](day-038-resource-warming/code) · [cds_api_impl.cc](https://github.com/envoyproxy/envoy/blob/v1.33.0/source/common/upstream/cds_api_impl.cc) · [listener_manager_impl.cc](https://github.com/envoyproxy/envoy/blob/v1.33.0/source/extensions/listener_managers/listener_manager/listener_manager_impl.cc) |
| Day 39 · Endpoint 更新与负载均衡 | `EDS` 移除端点时，为什么新请求立刻绕开它、已在途请求却能平稳收尾？加权轮询与最小在途请求（Least Request）如何在更新与 Locality 权重变化时分配流量？ | [code/](day-039-endpoint-update/code) · [endpoint/](https://github.com/envoyproxy/envoy/tree/v1.33.0/source/common/endpoint) · [cluster_manager_impl.cc](https://github.com/envoyproxy/envoy/blob/v1.33.0/source/common/upstream/cluster_manager_impl.cc) |
| Day 40 · 异常实例摘除 | 连续 `5xx` 触发摘除后，摘除时长如何随重试失败指数增长？`max_ejection_percent` 与 panic threshold 如何在级联故障时保住底线容量？ | [code/](day-040-outlier-detection/code) · [outlier_detection_impl.cc](https://github.com/envoyproxy/envoy/blob/v1.33.0/source/common/upstream/outlier_detection_impl.cc) |
| Day 41 · 代理过载保护 | 内存/连接压力升高时，`Overload Manager` 如何经 `scaled` 触发器逐级启用动作（如缩短超时、关闭 Keep-Alive、在入口返回 `503` 拒接新请求）并在压力回落后滞后恢复？ | [code/](day-041-overload-manager/code) · [overload_manager_impl.cc](https://github.com/envoyproxy/envoy/blob/v1.33.0/source/server/overload_manager_impl.cc) |
| Day 42 · 周复盘：动态路由与配置回退 | 如何组合四层资源模型、xDS ACK/NACK、Warming 依赖门控、端点优雅排空、Outlier 摘除与 Overload 保护，在坏配置、后端故障与过载并发注入下保持健康流量转发？ | [code/](day-042-dynamic-routing-lab/code) · [每日实验与验收](../ROADMAP.md#w6--envoy) |

## 在 Linux 或 WSL2 对照上游源码

```bash
(
  set -e
  envoy_tmp=$(mktemp -d)
  trap 'rm -rf -- "$envoy_tmp"' EXIT
  git clone --depth 1 --branch v1.33.0 https://github.com/envoyproxy/envoy.git "$envoy_tmp/envoy"
  rg -n "onConfigUpdate|warming|eject|OverloadAction" \
    "$envoy_tmp/envoy/source/extensions/config_subscription/grpc/grpc_subscription_impl.cc" \
    "$envoy_tmp/envoy/source/common/upstream/cds_api_impl.cc" \
    "$envoy_tmp/envoy/source/common/upstream/outlier_detection_impl.cc" \
    "$envoy_tmp/envoy/source/server/overload_manager_impl.cc"
)
```

## 周复盘验收

- **配置安全与原子激活。** 顺序下发有效配置、缺依赖配置（进入 `warming`）与非法坏配置（回发 `NACK` 且保持 `LKG version_info`），验证在线请求全程不断流且依赖就绪前绝不半生效。
- **动态摘除与容量兜底。** 注入后端优雅下线（新请求切走、在途请求排空完成）与连续 `5xx` 故障（自动摘除并在窗口后自动恢复），同时验证 `max_ejection_percent` 阻止全部实例被摘空。
- **过载保护与恢复。** 逐步拉高代理压力观察阶梯动作（缩减 Keep-Alive -> `503` 拒接新请求）及可观测指标计数，再验证压力回落至恢复阈值后正常恢复受理。

可直接进入 [Day 36 · Listener、Route、Cluster 与 Endpoint](day-036-proxy-resource-model/code) 开始运行本周实验。 [Step 2 路线图](../ROADMAP.md#w6--envoy)
