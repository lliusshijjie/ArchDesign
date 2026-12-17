---
week: 4
theme: "gRPC C++ 调用生命周期与 HTTP/2 传输栈"
days: "22–28"
status: ready
---

# Week 04 入门 · gRPC C++ 调用生命周期与 HTTP/2 传输栈

从一条持续收发的双向流 RPC `StreamSession` 开始。客户端和服务端复用同一条 HTTP/2 连接，客户端先后发起多个并发请求并陆续推送一条条 Protobuf 消息；其中一个大消息被拆成多个 HTTP/2 `DATA` 帧，另一个流在读端故意放慢速度，同时客户端在发送中途触发超时截止或半关闭，而某次建连瞬断发生在收到响应头之前。本周沿着这条主线，看 gRPC 如何把跨进程字节流封装成有明确边界、有所有权、有时间预算和明确提交界线的 RPC 调用。

阅读固定参考 gRPC [`v1.72.0`](https://github.com/grpc/grpc/releases/tag/v1.72.0)。上游核心传输栈与 C++ 封装采用 C++ 编写，本周配套实验全部采用自包含的 C++20 工程实现，在 Linux 或 WSL2 上运行。进入本章前，可以把 Week 03 里 NGINX 的“多进程共享监听 socket + HTTP/1.1 反向代理状态机与过滤器链”与 Week 04 里 gRPC 的“单条 TCP 连接多路复用 HTTP/2 Stream + 有状态调用生命周期（Ownership / Flow Control / Deadline / Commit Boundary）”对照着看。 [gRPC v1.72.0](https://github.com/grpc/grpc/releases/tag/v1.72.0) · [Week 03 · NGINX 导读](../week-03-nginx/00-primer.md)

## 先画一条双向 RPC 从序列化到 HTTP/2 传输的两层主线

```mermaid
flowchart LR
    subgraph 应用与调用层["应用与调用层 · C++ Surface & Call Lifecycle"]
        P[".proto / SerializationTraits\nProtoBufferWriter & Reader"] --> R["BidiReactor\nStartRead / StartWrite / StartWritesDone\nFinish / OnDone"]
        R --> F["Call Filters\nDeadline 与 Cancel 传播\nRetry Commit Boundary"]
    end
    subgraph 传输与分帧层["传输与分帧层 · LPM + chttp2"]
        L["5B Length-Prefixed Message\n(1B Compressed + 4B BE Len)"] --> H["9B HTTP/2 Frame\nHEADERS / DATA / WINDOW_UPDATE / RST_STREAM"]
        H --> W["Flow Control Windows\nStream 窗口 + Connection 窗口"]
        W --> T["TCP Socket\n多 Stream 交错字节流"]
    end
    F -->|出站切片与流控配额| L
    T -->|入站重组与解帧回调| F
```

gRPC 把复杂性拆成两层契约：上层 C++ `Callback` 表面把每一次读、写、半关闭与终结抽象成“**交出缓冲区所有权 → 异步完成交还 → `OnDone` 统一收口**”的状态机，并依靠 `grpc-timeout` 与“响应头前可重试、响应头后已提交”两条护栏守住语义边界；下层 `chttp2` 传输栈则把无边界的 TCP 字节切分并复用到同一连接的不同 HTTP/2 `Stream` 上，用 **5 字节 LPM 消息头**解决 Protobuf 不自界定长度的问题，用 **Stream + Connection 双层窗口**阻止慢读流拖死同一条连接上的健康流。

## 按七个问题读源码

| 单元 | 读完能解释什么 | 从哪里开始 |
|---|---|---|
| Day 22 · Proto 接口与消息成帧 | Protobuf 线格式为什么不能自己分帧？5 字节 LPM 头和 9 字节 HTTP/2 `DATA` 帧的边界怎样错位切分与重组？ | 从序列化特征到 `chttp2` DATA 帧收发路径： [serialization_traits.h](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/impl/serialization_traits.h) · [proto_buffer_writer.h](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/proto_buffer_writer.h) · [proto_buffer_reader.h](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/proto_buffer_reader.h) · [frame_data.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/frame_data.cc) · [parsing.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/parsing.cc) · [writing.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/writing.cc) |
| Day 23 · 双向流与 callback reactor | `StartRead`/`StartWrite` 到 `OnDone` 之间，消息缓冲的所有权如何流转？为什么同一方向并发两次操作会越界，`AddHold` 又保护了什么？ | 从双端回调基类到核心批处理调用： [client_callback.h](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/client_callback.h) · [server_callback.h](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/server_callback.h) · [call_op_set.h](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/impl/call_op_set.h) · [call.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/lib/surface/call.cc) |
| Day 24 · 半关闭与最终状态 | 客户端调用 `StartWritesDone` 关闭上行后，服务端怎样继续下行写入并以 `TRAILING HEADERS (grpc-status)` 收口？ | 对照 `END_STREAM` 标记与最终状态收敛： [client_callback.h](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/client_callback.h) · [server_callback.h](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/server_callback.h) · [frame_data.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/frame_data.cc) · [call.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/lib/surface/call.cc) |
| Day 25 · Deadline 与取消传播 | 客户端截止时间如何编码进 `grpc-timeout` 随请求传播？超时或取消时 `RST_STREAM` 怎样唤醒等待中的读写并释放调用资源？ | 从 call 层超时定时器到传输复位帧： [call.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/lib/surface/call.cc) · [chttp2_transport.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/chttp2_transport.cc) |
| Day 26 · HTTP/2 流量控制 | 读端放慢时，`Stream` 窗口与 `Connection` 窗口分别何时耗尽？`WINDOW_UPDATE` 什么时候发回，写缓冲和配额怎样阻塞单个慢流而不拖垮健康流？ | 从流控记账与发送调度入手： [flow_control.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/flow_control.cc) · [writing.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/writing.cc) · [parsing.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/parsing.cc) |
| Day 27 · 重试与请求提交边界 | 为什么只有收到服务端响应头（`Initial-Metadata`）之前失败才能安全重试？重试缓存、退避抖动与令牌桶节流如何防止雪崩？ | 从 client_channel 重试过滤器入手： [retry_filter.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/client_channel/retry_filter.cc) · [retry_service_config.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/client_channel/retry_service_config.cc) · [retry_throttle.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/client_channel/retry_throttle.cc) |
| Day 28 · 周复盘：有预算的双向 RPC | 如何把消息成帧、双向 Reactor、半关闭、Deadline 取消、HTTP/2 流控与重试提交边界组合成可控的双向流 RPC 运行时？ | 查看本周实验与验收要求： [每日实验与验收](../ROADMAP.md#w4--grpc) |

## 在 Linux 或 WSL2 对照上游源码

本周的 7 个配套实验均基于标准 Linux/POSIX 与 C++20 独立实现，**无需在本地编译庞大的 gRPC / Abseil / Protobuf 源码树**即可完成构建和 `ctest` 验证。

若想在本地同步检索 `v1.72.0` 上游符号位置，可在 Linux 或 WSL2 的临时目录中浅克隆一次仓库（退出子 Shell 后自动清理，不占用仓库目录）：

```bash
(
  set -e
  grpc_tmp=$(mktemp -d)
  trap 'rm -rf -- "$grpc_tmp"' EXIT
  git clone --depth 1 --branch v1.72.0 https://github.com/grpc/grpc.git "$grpc_tmp/grpc"
  rg -n "ClientBidiReactor|ServerBidiReactor|StartRead|StartWrite|AddHold|RemoveHold|OnDone" \
    "$grpc_tmp/grpc/include/grpcpp/support/client_callback.h" \
    "$grpc_tmp/grpc/include/grpcpp/support/server_callback.h"
)
```

## 周复盘验收

- **跨层边界与流控隔离。** 将大消息跨多个 HTTP/2 `DATA` 帧切分、将多条短消息合并在单帧并混入另一条 Stream 传输，同时放慢其中一条流的读端消费，验证解帧还原零偏差且阻塞的流只受限于自身配额而不饿死健康流。
- **所有权、半关闭与终态收敛。** 追踪全双工 `StartRead`/`StartWrite`、`StartWritesDone` 半关闭以及 `AddHold`/`RemoveHold` 计数，确保每条消息缓冲严格遵循“调用方 → 运行时 → 调用方”交接，且无论正常结束还是取消，最终 `grpc-status` 与 `OnDone` 严格按屏障触发一次。
- **预算传播与安全重试边界。** 注入超时/取消与首包前/首包后两类瞬断故障，验证 Deadline 下传及资源及时释放，同时确认服务端一旦回传响应头便立刻提交当前尝试、绝不重复重放已提交请求。

接下来进入 Day 22，先从最底层的线上字节边界入手，把 Protobuf 线格式、5 字节 LPM 消息帧与 9 字节 HTTP/2 `DATA` 帧的跨层切分与重组在真实 `socketpair` 上跑通。 [Day 22 · Proto 接口与消息成帧](day-022-proto-and-framing/README.md) · [Step 2 路线图](../ROADMAP.md#w4--grpc)
