---
day: "22"
week: 4
delivered_on: "2026-12-16"
title: "Proto 接口与消息成帧"
tool: "gRPC v1.72.0"
source:
  - "include/grpcpp/impl/serialization_traits.h: SerializationTraits"
  - "include/grpcpp/support/proto_buffer_writer.h: ProtoBufferWriter"
  - "include/grpcpp/support/proto_buffer_reader.h: ProtoBufferReader"
  - "src/core/ext/transport/chttp2/transport/frame_data.cc: grpc_chttp2_data_parser_parse, grpc_chttp2_encode_data"
  - "src/core/ext/transport/chttp2/transport/parsing.cc: grpc_chttp2_perform_read"
  - "src/core/ext/transport/chttp2/transport/writing.cc: grpc_chttp2_begin_write"
patterns:
  - "用 5 字节 Length-Prefixed Message (1B Compressed-Flag + 4B BE Length) 弥补 Protobuf 不自界定消息边界的缺陷"
  - "严格隔离三层边界：TCP 读块 != HTTP/2 9B 帧边界 != 5B LPM 消息边界"
  - "在读完 5 字节 LPM 头后立即校验压缩协商与 max_message_bytes，超限零缓冲拒绝"
  - "流结束 (END_STREAM) 时检查半截 LPM 头或残缺载荷，拒绝静默吞掉截断消息"
prerequisites:
  - "Week 04 导读"
  - "Day 10 输入 Buffer 与 TCP 消息分帧"
estimated_minutes: 105
primary_language: "C++20"
environment: "Linux / WSL2"
---

# Day 22 · Proto 接口与消息成帧

> gRPC 在应用消息与 HTTP/2 传输层之间插入了一层极薄却不可或缺的 **5 字节 Length-Prefixed Message（LPM）** 协议头：Protobuf 线格式本身没有长度边界（连全默认字段都可以编码成 0 字节），而 HTTP/2 `DATA` 帧只负责按窗口和 `MAX_FRAME_SIZE` 切分字节流；因此 1 条 Protobuf 消息可能横跨多个 `DATA` 帧，1 个 `DATA` 帧也可能合并多条 LPM，甚至把下一条消息的 5 字节头拆成两半。

## 0. 工程问题与运行前预测

将 Protobuf 直接跑在 HTTP/2 上时，若开发者混淆了“消息”“LPM 帧”和“HTTP/2 DATA 帧”的边界，上线后最常出现三类隐蔽缺陷：

1. **以为 1 个 HTTP/2 `DATA` 帧 = 1 条 Protobuf 消息**：一旦单个请求超过 `SETTINGS_MAX_FRAME_SIZE`（默认 16 KiB）或因流控窗口被切分，或者同一流连续快速发送多条小消息被合并进同一个 `DATA` 帧，接收端按帧直接 `ParseFromArray()` 就会出现半包解析失败或合并覆盖旧消息；
2. **忽略全默认字段的 0 字节 proto3 消息**：如果解帧器把 `msg_len == 0` 当成“需要等负载字节”或者用 `payload.empty()` 判断是否还没读完，零字节的合法 proto3 消息（如心跳空结构体）就会永远卡在缓冲区里；
3. **先分配大缓冲再检验大小，或截断时静默丢尾包**：遇到声明 2 GiB 的恶意长度头直接 `reserve(len)` 触发 OOM；或在收到对端 `END_STREAM` 时没有核对残余字节，把截断到一半的请求当成正常结束。

今天通过 `socketpair` 真实字节流上的三层拆解实验，**对照消息、长度前缀和 HTTP/2 DATA 帧的边界**，回答四个具体问题：

1. 为什么两段合法的 Protobuf 字节串直接拼接后还能“正常解码”，结果却把第一条消息静默吞掉？
2. 5 字节 LPM 头和 9 字节 HTTP/2 `DATA` 帧头分别保护谁的边界？当两者与底层 TCP `recv` 块全部错位时，状态机如何无损还原？
3. 同一条 HTTP/2 连接上，Stream 1 被打成“半截 LPM 头”时，插入另一条带 `PADDED` 标志的 Stream 3 帧会不会串台？
4. 在 `max_message_bytes`、未协商压缩标记以及 `END_STREAM` 半截尾包三种边界故障下，解帧器应在哪一步拦截？

### 运行前预测

- **预测 1（跨帧拆分与 5B LPM 头撕裂）**：将 58B 和 20B 两份 `OrderEvent` 直接拼接解码时，第二条的 `seq=102` 会覆盖第一条的 `seq=101`；而封装成 63B + 25B（共 88B）LPM 并按 `max_frame_size=16` 切成 6 个 `DATA` 帧后，`DATA#4`（第 5 个帧 `frame#5`）在交付完第一条消息后会刚好剩下 **1 字节**（第二条消息的 `Compressed-Flag`），直到 `frame#7` 结束才凑齐 2 条完整消息且残余归零。
- **预测 2（多帧合并、0B proto3 与流间隔离）**：在同一个 Stream 1 `DATA` 帧内塞入 3 条完整 LPM（含 1 条全默认 0B proto3 消息）外加第 4 条的 3 字节 LPM 头，读完该帧后应立刻产出 **3 条**消息并保留 `pending_lpm=3B`；中间穿插 Stream 3 带 `pad_length=5` 的 `PADDED DATA` 帧不会干扰 Stream 1 状态，最后 Stream 1 `DATA#2` 到齐后产出全部 4 条消息。
- **预测 3（提前拒绝与截断报错）**：`Compressed-Flag=1` 开启协商时可将重复载荷 LPM 从 114B 压至 33B，关闭协商则报错 `INTERNAL(compression_not_negotiated)`；声明 512B 超过 `max=64` 时应在读完 5B 头当场失败（`RESOURCE_EXHAUSTED`），峰值缓冲不超过 **5 字节**；声明 20B 只到 9B 即遇 `END_STREAM` 时必须返回截断错误。

## 1. 架构设计：Protobuf、5B LPM 与 9B HTTP/2 DATA 帧的三层边界

```mermaid
flowchart LR
    subgraph 应用消息层["1. Protobuf Wire（无自界定长度）"]
        M1["OrderEvent #1 (58B)\nTag+Varint / LengthDelim"]
        M2["OrderEvent #2 (20B)\n或 0B 默认 proto3"]
    end
    subgraph gRPC分帧层["2. gRPC LPM（5B 长度前缀）"]
        L1["[Flag=0 | Len=58] + 58B"]
        L2["[Flag=0 | Len=20] + 20B"]
    end
    subgraph HTTP2传输层["3. HTTP/2 9B 帧 + TCP 读块"]
        D1["DATA #1 (16B)"]
        D2["DATA #2 (16B)"]
        D3["DATA #3 (16B)"]
        D4["DATA #4 (15B尾 + 1B L2头)"]
        D5["DATA #5 (4B L2头 + 12B体)"]
        D6["DATA #6 (8B尾, END_STREAM)"]
    end
    M1 --> L1
    M2 --> L2
    L1 --> D1
    L1 --> D2
    L1 --> D3
    L1 --> D4
    L2 --> D4
    L2 --> D5
    L2 --> D6
```

各层结构的所有权与生命周期边界：

| 层次 | 帧头开销 | 负责切分 / 保护的对象 | 状态归属 | 越界或截断时的处理 |
|---|---|---|---|---|
| Protobuf 线格式 | 变长 Tag + Varint（无消息总长） | 单条消息内部字段编号与类型 | 消息序列化/反序列化瞬态 | 直接拼接两消息会被合并覆盖，无法自检截断 |
| gRPC LPM 层 | 5 字节（1B `Compressed-Flag` + 4B BE `Length`） | 在单条 Stream 字节流上切出一条条完整消息 | 每条 Stream 独占一个 `LpmDeframer` | 读完 5B 头立刻检查 `Flag` 与 `max_message_bytes`；`END_STREAM` 检查残余 |
| HTTP/2 Frame 层 | 9 字节（24b `Length` + 8b `Type` + 8b `Flags` + 31b `StreamID`） | 多条并发 Stream 复用同一条 TCP 连接；受 `max_frame_size` 和流控限制 | 整条连接独占 `Http2ConnectionDemuxer` | 帧长超限报 `FRAME_SIZE_ERROR`；`PADDED` 无效报 `PROTOCOL_ERROR` |
| TCP `socketpair` | 无应用层边界 | 内核字节流分片与粘包（实验中刻意使用 4B~7B `recv` 块） | 内核收发缓冲区 | 任何长度的短读都由上层状态机平滑拼接 |

## 2. 上游 gRPC 源码走读（`v1.72.0`）

对应实现集中在以下六个核心文件（固定参考 [`v1.72.0`](https://github.com/grpc/grpc/releases/tag/v1.72.0)）：

1. **C++ Protobuf 序列化与零拷贝粘合**：
   - [`include/grpcpp/impl/serialization_traits.h`](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/impl/serialization_traits.h) 定义 `SerializationTraits<Message>` 模板钩子，负责在 C++ 对象与底层 `ByteBuffer`（slice buffer）之间转换；
   - [`include/grpcpp/support/proto_buffer_writer.h`](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/proto_buffer_writer.h) 与 [`include/grpcpp/support/proto_buffer_reader.h`](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/proto_buffer_reader.h) 分别实现 `ZeroCopyOutputStream` 与 `ZeroCopyInputStream`，让 Protobuf 序列化/反序列化直接读写核心的 `grpc_slice_buffer` 切片链，避免先拼整块连续 `std::string` 再拷贝。
2. **HTTP/2 帧头解析与连接调度**：
   - [`src/core/ext/transport/chttp2/transport/parsing.cc`](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/parsing.cc) 负责从 TCP 读取切片、解析 9 字节 HTTP/2 帧头并按帧类型与 `stream_id` 派发给对应流；
   - [`src/core/ext/transport/chttp2/transport/writing.cc`](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/writing.cc) 在 `grpc_chttp2_begin_write()` 中把待发送流的切片按 `MAX_FRAME_SIZE` 与流控配额装入 HTTP/2 `DATA` 帧写网。
3. **DATA 帧解包与 gRPC 消息定界**：
   - [`src/core/ext/transport/chttp2/transport/frame_data.cc`](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/frame_data.cc) 剥离 HTTP/2 `DATA` 帧（含 `PADDED`）后，在 `grpc_chttp2_data_parser_parse` 里解析 5 字节 LPM 前缀（`Compressed-Flag` + 4B 大端长度），凑齐整条消息后才向上交付，并在 `END_STREAM` 时捕获半截消息错误。

### 同步核对上游符号的检索命令

```bash
rg -n "SerializationTraits|ProtoBufferWriter|ProtoBufferReader" \
  include/grpcpp/impl/serialization_traits.h \
  include/grpcpp/support/proto_buffer_writer.h \
  include/grpcpp/support/proto_buffer_reader.h
rg -n "grpc_chttp2_data_parser_parse|grpc_chttp2_encode_data" \
  src/core/ext/transport/chttp2/transport/frame_data.cc
rg -n "grpc_chttp2_begin_write" src/core/ext/transport/chttp2/transport/writing.cc
```

### 可迁移的 5 项工程手法

1. **协议分层只解决自己那一层的边界**：Protobuf 只管字段编解码；LPM 只管单流里的消息定界；HTTP/2 帧头只管连接级多路复用。各层之间绝不假设帧大小对齐。
2. **长度头校验前置（Header-First Admission）**：在刚读满固定 5 字节长度头、还没有为载荷分配大块内存前，第一时间检查 `max_message_bytes` 和压缩标记，把恶意大包或协议错包挡在内存放大之前。
3. **显式处理零长度载荷边界**：`msg_len == 0` 在很多协议（如 proto3 全默认消息、空心跳）里是合法的；解析状态机必须在读完长度头后立刻交付，不能落入“等下一字节触发”的死状态。
4. **流级解帧状态必须按 `stream_id` 隔离**：HTTP/2 允许不同 Stream 的 `DATA` 帧交错到达，因此半截 LPM 头和未完载荷缓冲必须放在 `Http2StreamState` 内，而不能放在连接级缓冲里。
5. **用 `END_STREAM` 作为截断完整性守门员**：当流收到结束标记时，只要还留有 1~4 字节头部或半截载荷，都说明发生了写端崩溃或链路截断，必须显式返回错误。

### 不适用边界（反例）

- **单消息极简 UDP 报文或自带固定分隔符的文本行协议**：如果底层报文天然有边界（如 UDP datagram，一包即一请求）且没有流式多消息拼接需求，额外再包一层 5 字节 LPM 与 9 字节 HTTP/2 帧头纯属冗余开销。
- **需要把整块原始字节流当成非结构化文件传输的协议**：对于动辄数 GiB 的单一 blob 下载，HTTP/1.1 或原生 HTTP/2 `DATA` 流直接流式消费更合理，不应该强行把整个大文件装进单条受 `max_message_bytes` 限制的 Protobuf LPM 消息里。

## 3. 故障定位表与 PR 评审练习

### 第一断点定位表

| 故障现象 | 第一断点检查点 | 常见根因 | 修复方向 |
|---|---|---|---|
| 发了一条全默认字段的 proto3 消息，对端一直等不到回调直到超时 | `LpmDeframer::feedBytes()` 读满 5B 头分支 | 进入 `kReadingPayload` 时没判 `msg_len == 0`，状态机在等不存在的载荷字节 | 读满 5B 头后若 `msg_len == 0` 直接交付空消息并重置为 `kReadingHeader` |
| 两条消息粘在一起发送，对端只收到第二条（第一条字段神秘丢失） | 发送/接收链路是否缺失 `encodeLpm` / `LpmDeframer` | 直接拼接了两段裸 Protobuf 字节后整体传给 `ParseFromString()`，同号标量字段后者覆盖前者 | 所有消息必须经 5 字节 LPM 封装和 `LpmDeframer` 逐条切出后再反序列化 |
| 客户端发送一个大数字长度头就把服务端内存打爆 OOM | `LpmDeframer::feedBytes()` 解析 `msg_len` 处 | 没有先检查 `msg_len > max_message_bytes`，或直接 `payload_buf_.resize(msg_len)` 预分配 | 读满 5B 头立刻拦截超限并返回 `RESOURCE_EXHAUSTED`，禁止提前按声明值分配 |
| 开了 HTTP/2 多路复用后，Stream 1 半包被 Stream 3 的数据插队拼坏 | `Http2ConnectionDemuxer::dispatchFrame()` | 把 `LpmDeframer` 错放在连接级对象上，所有 `stream_id` 共用同一个缓冲区 | 为每个 `stream_id` 维护独立的 `Http2StreamState` 与 `LpmDeframer` |

### PR 变更评审练习

假设同事在重构 `LpmDeframer::onEndStream()` 和 `feedBytes()` 时提交了如下修改：

```cpp
LpmStatus LpmDeframer::onEndStream() {
    // 连接都要关了，缓冲区里没凑齐的半截字节直接清空省内存
    header_len_ = 0;
    payload_buf_.clear();
    state_ = State::kReadingHeader;
    return LpmStatus::kOk;
}
```

请指出这段改动掩盖的线上隐患：
- **静默吞掉半截截断消息（Silent Data Truncation）**：如果对端发送线程在写完 5 字节 LPM 头（声明 100 字节）和前 40 字节载荷后崩溃，或者网络中间层提前发出了异常结束标记，原状态机正处于 `kReadingPayload`（或 `header_len_ > 0`）。把它直接清空并返回 `kOk`，会让业务层误以为“该流共发送了 0 条（或 N 条）消息并正常结束”，丢失最后一条消息却没有任何报警或错误码；正确做法是只要 `header_len_ > 0 || state_ == State::kReadingPayload` 就返回 `INTERNAL(truncated_lpm_at_end_stream)`。

## 4. C++20 实验与实时验证

实验源码位于 [code/](code/)，无任何第三方库依赖（仅用标准 Linux `socketpair`、`std::thread` 与 C++20 STL）：

- [CMakeLists.txt](code/CMakeLists.txt)：Linux 平台校验与 3 组 `ctest` 验证用例；
- [proto_wire.hpp](code/proto_wire.hpp) / [proto_wire.cpp](code/proto_wire.cpp)：手写 Protobuf Varint / ZigZag / Tag 编解码，验证 proto3 默认值 0 字节编码与拼接覆盖现象；
- [grpc_lpm.hpp](code/grpc_lpm.hpp) / [grpc_lpm.cpp](code/grpc_lpm.cpp)：5 字节 LPM 编码、确定性 `x-rle` 压缩与流式 `LpmDeframer` 状态机（含 `0B` 消息、超限提前拒接与截断检测）；
- [http2_framing.hpp](code/http2_framing.hpp) / [http2_framing.cpp](code/http2_framing.cpp)：RFC 9113 9 字节帧编码、按 `max_frame_size` 切分 `DATA` 帧及 `Http2ConnectionDemuxer`（含 `PADDED` 与 `END_STREAM` 处理）；
- [framing_scenarios.hpp](code/framing_scenarios.hpp) / [framing_scenarios.cpp](code/framing_scenarios.cpp) / [main.cpp](code/main.cpp)：基于真实 `socketpair` 错位分片的 3 组场景及 CLI 入口。

### 在 Linux 或 WSL2 构建并运行测试

所有构建和产物均放在系统 `/tmp` 临时目录中，退出后自动清理，不污染仓库目录：

```bash
(
  set -euo pipefail
  build=$(mktemp -d /tmp/day022-build-XXXXXX)
  trap 'rm -rf -- "$build"' EXIT
  cmake -S step2/week-04-grpc/day-022-proto-and-framing/code -B "$build"
  cmake --build "$build" --parallel 4
  (cd "$build" && ctest --output-on-failure -V)
)
```

### 实测输出（WSL2 Linux 6.6.87 / GCC 13.3.0 / CMake 3.28.3）

在 WSL2 Ubuntu 24.04（`g++ 13.3.0`、`cmake 3.28.3`、`-Wall -Wextra`）下零警告编过并运行全部 3 项 CTest（同时通过 `-fsanitize=address,undefined` 检查），实测输出如下：

```text
1: === Scenario 1: split_across_data_frames ===
1: [raw proto concat] len1=58B + len2=20B -> merged seq=102 symbol=ETH-USDT (msg1 lost without LPM)
1: [encode] lpm1=63B lpm2=25B total=88B -> data_frames=6 (max_frame_size=16)
1:   [frame#2 stream=1 wire=16B unpadded=16B end_stream=0] -> emitted=0 pending_lpm=11B status=OK
1:   [frame#3 stream=1 wire=16B unpadded=16B end_stream=0] -> emitted=0 pending_lpm=27B status=OK
1:   [frame#4 stream=1 wire=16B unpadded=16B end_stream=0] -> emitted=0 pending_lpm=43B status=OK
1:   [frame#5 stream=1 wire=16B unpadded=16B end_stream=0] -> emitted=1 pending_lpm=1B status=OK
1:   [frame#6 stream=1 wire=16B unpadded=16B end_stream=0] -> emitted=1 pending_lpm=12B status=OK
1:   [frame#7 stream=1 wire=8B unpadded=8B end_stream=1] -> emitted=2 pending_lpm=0B status=OK
1: PASS: Scenario 1 verified 1 large msg across 4 DATA frames + split 5B LPM header across frame#4/#5.
1/3 Test #1: day022_split_across_data_frames ............   Passed    0.00 sec

2: === Scenario 2: coalesced_and_interleaved_streams ===
2:   [frame#3 stream=1 wire=44B unpadded=44B end_stream=0] -> emitted=3 pending_lpm=3B status=OK
2:   [frame#4 stream=3 wire=42B unpadded=36B end_stream=1] -> emitted=1 pending_lpm=0B status=OK
2:   [frame#5 stream=1 wire=28B unpadded=28B end_stream=1] -> emitted=4 pending_lpm=0B status=OK
2: PASS: Scenario 2 verified 3 coalesced LPMs (with 0B proto3), 3B partial header, PADDED stream 3, and isolation.
2/3 Test #2: day022_coalesced_and_interleaved_streams ...   Passed    0.00 sec

3: === Scenario 3: limits_compression_and_truncation ===
3: [compression=on] raw_lpm=114B compressed_lpm=33B -> decoded OK
3: [compression=off] status=INTERNAL(compression_not_negotiated)
3: [flag=2] status=INTERNAL(invalid_compressed_flag)
3: [oversize max=64 declared=512] status=RESOURCE_EXHAUSTED peak_buffered=5B
3: [truncated declared=20 got=9 + END_STREAM] status=INTERNAL(truncated_lpm_at_end_stream) emitted=0
3: PASS: Scenario 3 verified compression flag, early size limit, and END_STREAM truncation.
3/3 Test #3: day022_limits_compression_and_truncation ...   Passed    0.00 sec

100% tests passed, 0 tests failed out of 3
```

对照运行结果与运行前预测：
- **Scenario 1**：裸拼接 `58B + 20B` 直接覆盖成了 `seq=102 ETH-USDT`；开启 LPM 后 `frame#2`..`#4` 仅累加载荷（`11B -> 27B -> 43B`），`frame#5`（第 4 个 `DATA` 帧）交付第一条后恰好停在 `pending_lpm=1B`，`frame#7` 携 `end_stream=1` 收齐第 2 条消息且 `pending_lpm=0B`（注：其中 `frame#1` 为该流的 `HEADERS` 帧）。
- **Scenario 2**：`frame#3`（Stream 1 首个 `DATA` 帧）单帧交付 3 条（含 0B 默认 `OrderEvent{}`）并滞留 3B 半截帧头；`frame#4`（Stream 3 `PADDED`）剥离 1B 长度字节与 5B 填充后还原 36B 载荷；`frame#5` 补齐 Stream 1 的第 4 条消息。
- **Scenario 3**：验证了 `x-rle` 压缩协商开关、`flag=2` 非法标志拦截、`512B > 64B` 在仅缓冲 `5B` 头时即被 `RESOURCE_EXHAUSTED` 驳回，以及 `END_STREAM` 截断报错。

*(注：本实验已完整验证于 WSL2 Linux x86_64 环境，未在原生 Windows Winsock 或编译完整上游 `grpc/grpc` 库下运行。)*

## 5. 迁移检查表

- **接口与生命周期**：上层解帧器是否把“0 字节消息”“超限消息头拒接”和“流结束半包检查”作为显式状态分支？
- **测试覆盖**：测试集是否把读缓冲区切块设成与上层帧头（如 9B、5B）互质的奇数大小，强迫触发跨读取边界拆分？
- **可观测性**：能否按 `stream_id` 单独查看当前阻塞的 `pending_header_bytes`、`pending_payload_bytes` 与拒绝原因（超限/解压失败/截断）？

## 6. 练习与自测

- **基础题**：把 Scenario 1 中的 `reader_chunk_bytes` 从 `5` 改成 `1`（逐字节从 `socketpair` 读取），并把 `max_frame_size` 改成 `7`，重新运行验证最终还原的消息是否依然逐字段相等。
- **进阶题**：在 `Http2ConnectionDemuxer` 中增加一个按流限制的 `max_total_stream_bytes` 配额，并在 Scenario 3 里验证“单条合法短消息累加超过流总配额”和“单条消息超过 `max_message_bytes`”两类不同拦截时机。
- **挑战题**：参考 gRPC 的 `ProtoBufferWriter` 思路，把 `encodeOrderEvent` + `encodeLpm` + `sliceIntoDataFrames` 改造成尽量少做中间 `std::string` 拼接的分片输出（`std::vector<std::string_view>` 或切片缓冲链表），统计减少的拷贝字节数。

<details>
<summary>自测题与答案（点击展开）</summary>

1. **为什么 Protobuf 自身能用 `Length-delimited (wire type 2)` 表示嵌套子消息和字符串，却依然无法在 TCP/HTTP/2 流里自己充当顶层消息边界？**
   > Protobuf 的顶层 `Message` 外层并没有包裹任何长度头，仅仅是 `field_1 | field_2 | ...` 的平铺列表。当两条同类型消息紧挨着拼在一起时，反序列化器会把它当成同一条消息的后续字段继续解析，标量字段直接被后一条消息覆盖、repeated 字段被合并，甚至空消息直接占 0 字节导致无法区分发了 0 条还是 N 条空消息。
2. **为什么 LPM 解帧器必须在读满 5 字节头时就检查 `max_message_bytes`，而不是等载荷收齐再查？**
   > 若等到收齐再查，恶意或出错的发送端只需在 5 字节头里填一个接近 2 GiB 的长度再慢吞吞发字节，就能把接收端的内存撑爆；在读完 5 字节头当场拒绝（`RESOURCE_EXHAUSTED`）可以把单流峰值缓冲死死锁在 5 字节以内。
3. **如果一个 HTTP/2 `DATA` 帧携带了 `PADDED` 标志和 5 字节填充，这 5 字节填充会进入上层的 `LpmDeframer` 吗？**
   > 不会。`PADDED` 是 HTTP/2 `DATA` 帧传输层的对齐/混淆手段，由 `Http2ConnectionDemuxer` 在分发给 `LpmDeframer` 之前（按第 1 字节 `pad_length` 去掉首 1 字节和末尾 `pad_length` 字节）剥除干净，上层 `LpmDeframer` 永远只看到去填充后的纯 LPM 字节。

</details>

## 7. 模式卡片与下节预告

- **模式名称**：Layered Stream Framing（双层流式定界：HTTP/2 9B 多路帧 + gRPC 5B 消息长度前缀）
- **核心不变量**：`TCP read != HTTP/2 DATA != LPM message != Protobuf payload`；每条 Stream 独立保存半包状态并在读完 5B 长度头时立刻执行大小准入。
- **下节预告 · Day 23**：[双向流与 callback reactor](../day-023-bidi-reactor/README.md)——拿到解码好的消息之后，进入 C++ Callback API 的 `ClientBidiReactor` 与 `ServerBidiReactor`，把全双工 `StartRead`/`StartWrite` 的缓冲区所有权流转、`AddHold`/`RemoveHold` 以及 `OnDone` 终态屏障在多线程下彻底钉死。
