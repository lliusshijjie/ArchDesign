---
day: "10"
week: 2
title: "输入 Buffer 与 TCP 消息分帧"
tool: "Muduo"
upstream: "Muduo v2.0.2 (b55b0ac)"
delivered_on: "2026-12-05"
estimated_minutes: 100
primary_language: "C++20"
---

# Day 10 · 输入 Buffer 与 TCP 消息分帧

> 一句话结论：TCP 只交付字节流，不保证消息边界。Muduo 把每次读到的字节追加进连接的输入 `Buffer`，`onMessage` 每次被调用时，解析器只消费凑齐的完整帧，不完整的部分原样留在 `Buffer` 里等下一次。

## 0. 工程问题

聊天服务用“4 字节长度 + 负载”协议。线上偶发两类故障：消息偶尔丢失，或两条消息粘成一条。排查结果往往是：解析代码假设“一次回调 = 一条消息”。

要回答：

1. 字节从 socket 到 `Buffer` 走哪条路径？空间不够怎么办？
2. 半个帧头、半个负载到达时，解析器应把它们放在哪里？
3. 一次回调里到了多个帧外加半个帧，顺序和剩余字节是什么？

**先预测**：客户端先发 `[00 00]`，再发 `[00 05]`，最后发 `hello`。服务端的 `onMessage` 会被调用几次？每次结束后 `Buffer` 还剩几字节？（答案在第 4 节。）

## 1. 路径：字节怎么进入用户态

```mermaid
flowchart LR
    S[内核 socket 缓冲] -->|"readv 两段"| B["inputBuffer_\n(vec0: Buffer 可写区)"]
    S -->|"空间不够才用"| X["栈上 extrabuf 64KiB"]
    X -->|append 扩容| B
    B --> M["messageCallback_(conn, &inputBuffer_)"]
    M --> C["LengthHeaderCodec::onMessage\n循环: 凑齐就消费"]
    C -->|不足一帧| B
```

源码路径（固定 [v2.0.2](https://github.com/chenshuo/muduo/tree/v2.0.2)）：

1. 入口：[`TcpConnection::handleRead`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L347) 调 `inputBuffer_.readFd`。`n > 0` 调用 `messageCallback_`，`n == 0` 进 `handleClose`，`n < 0` 进 `handleError`。
2. 读取：[`Buffer::readFd`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/Buffer.cc#L25) 用 `readv` 一次读入两段：`Buffer` 的可写区和栈上 64KiB 的 `extrabuf`。可写区够 64KiB 时只用一段。读到的字节超过可写区时，把多出来的部分 `append` 到 `Buffer`（触发扩容或搬移）。这样省掉一次 `ioctl(FIONREAD)`，也避免预先分配大缓冲。
3. 布局：`Buffer` 是 `[prependable | readable | writable]`，初始预留 8 字节头部空间（`kCheapPrepend`），之后可以不搬数据地写长度头。
4. 解析：示例的 [`LengthHeaderCodec::onMessage`](https://github.com/chenshuo/muduo/blob/v2.0.2/examples/asio/chat/codec.h#L21) 在循环里：不足 4 字节就返回；读出长度；长度非法就报错并 `shutdown()`；字节够 `4 + len` 才 `retrieve` 头、交付负载、`retrieve` 负载；否则 `break`，什么都不消费。

### 不变量

- `Buffer` 的 `[readerIndex, writerIndex)` 之间是“已收到但未消费”的字节。**未消费就不要 `retrieve`**，下一次回调从原位继续。
- 解析器必须循环处理，因为一次回调里可能有零、一或多个完整帧。
- 回调不拥有数据，返回前没消费的字节仍属于连接。

## 2. 设计技巧

1. **未消费字节留在连接上**：解析状态就是 `Buffer` 本身，不用额外的“半包缓存”。
2. **先检查长度再分配**：上游检查 `len > 65536 || len < 0`，防止恶意声明超大长度让服务端无限等待、无限增长。
3. **`readv` + 栈上溢出区**：小缓冲常驻、大突发临时借栈，兼顾内存和系统调用次数。
4. **`prepend` 写长度头**：先写负载，再把长度放进预留的头部空间，避免移动数据。

## 3. 反例与边界

| 看起来对的做法 | 实际问题 | 更好的做法 |
|---|---|---|
| 一次 `onMessage` 当作一条消息 | 粘包或半包时丢消息、错位 | 循环解析，凑不齐就不消费 |
| 头部读到一半就 `retrieve(4)` | 负载没到齐时，下次无法再看到长度 | 用 `peek` 看头，整帧到齐再一起 `retrieve` |
| 长度不设上限 | 一个坏头占住一个连接的内存 | 上限 + 违规断连 |
| 发现坏头后只 `shutdown()` | 上游自己标了 `FIXME: disable reading`：读端仍开着，坏字节仍留在 `Buffer` | 同时停止读取或直接 `forceClose` |
| 用 `*(int32_t*)peek()` 取长度 | 上游注释写着 SIGBUS：对齐和字节序都可能有问题 | 用 `Buffer::peekInt32()`（内部 `memcpy` + 字节序转换） |

**压力下会发生什么**

- 慢速发送者：一帧被拆成很多次回调，每次只做长度检查，开销小。
- 大突发：`readFd` 通过 `extrabuf` 一次读最多约 128KiB，`Buffer` 随之增长，不会截断。
- 对端半关闭：`n == 0` 时进入 `handleClose`，`Buffer` 里的半帧被丢弃（Day 13 详述）。

## 4. 实验

实验不依赖外部 Muduo 库或 Boost，直接复用 Day 08 的 `epoll` Reactor，并在本地实现了带 `readv` + `extrabuf` 的 `InputBuffer` 以及 `LengthHeaderCodec` 分帧解析器，记录每次回调前后缓冲字节数与交付的帧。

| 文件 | 职责 |
|---|---|
| [`input_buffer.hpp`](code/input_buffer.hpp) / [`input_buffer.cpp`](code/input_buffer.cpp) | `[prependable \| readable \| writable]` 输入缓冲、`::readv` 两段读（含 64 KiB 栈上 `extrabuf`）、`peekInt32` 与 `prepend` |
| [`length_header_codec.hpp`](code/length_header_codec.hpp) / [`length_header_codec.cpp`](code/length_header_codec.cpp) | 4 字节大端长度前缀循环分帧、65536 上限检查与非法长度 `shutdown` 回调 |
| [`framing_server.cpp`](code/framing_server.cpp) | 复用 Day 08 `EventLoop` 的单线程接入循环，记录每次读入后的 `before / after / frames` |
| [`client.cpp`](code/client.cpp) | 阻塞式客户端，发送任意字节片段 |
| [`scenarios.cpp`](code/scenarios.cpp) | 五个场景与断言 |
| [`main.cpp`](code/main.cpp) | 编排 |

客户端每发一段，就等服务端多完成一次读入回调再发下一段，这样每段对应单独一次回调，不依赖 `sleep`。

**运行**（Linux / WSL2，只需 `g++`、`cmake`，不依赖 Boost 或上游构建；全部在临时目录构建并自动清理）

```bash
(
  set -eu
  build=$(mktemp -d "${TMPDIR:-/tmp}/archdesign-day010-XXXXXX")
  trap 'rm -rf -- "$build"' EXIT
  cmake -S step2/week-02-muduo/day-010-buffer-and-framing/code -B "$build"
  cmake --build "$build" --parallel 2
  cd "$build"
  ctest --output-on-failure -V
)
```

**实测输出**（WSL2 Ubuntu 20.04、GCC 9.4.0、CMake 3.16.3，CTest `1/1` 通过）

```text
== Buffer::readFd ==
可写 16，到达 10：读到 10，Buffer 可读 10，可写 6
可写 6，再到达 3000：读到 3000，Buffer 可读 3010
append 7 字节后 prepend 4 字节头：可读 11，peekInt32 = 7
OK

== 拆开的帧头：2 + 2 字节，再发负载 ==
read#  before   after    frames
1      2        2        []
2      4        4        []
3      9        0        ["hello"]
OK

== 拆开的负载：先发 头+3 字节，再发剩余 ==
read#  before   after    frames
1      7        7        []
2      14       0        ["0123456789"]
OK

== 连续多帧：一次发 2 帧 + 半个第 3 帧，再补齐 ==
read#  before   after    frames
1      20       6        ["one","two"]
2      9        0        ["third"]
OK

ERROR Invalid length 70000
== 非法长度：声明 70000 字节（上限 65536） ==
read#  before   after    frames
1      6        6        []
客户端读到 EOF: 是
OK

ALL SCENARIOS PASSED
```

| 实验 | 对应上游分支 | 结论 |
|---|---|---|
| `readFd` 空间够 / 不够 | `n <= writable` / `append(extrabuf)` | 内容和顺序不变，`Buffer` 自动扩容 |
| 拆开的帧头 | `readableBytes() < kHeaderLen` 直接返回 | 2、4 字节都不消费（**预测答案**：3 次回调，剩余 2、4、0） |
| 拆开的负载 | `else break` | 头也不消费，第二次回调的 `before` = 7 + 7 |
| 连续多帧 | `while` 循环 | 一次回调交付 2 帧，剩余 6 字节半帧 |
| 非法长度 | `len > 65536` → `shutdown()` | 坏头字节仍留在 `Buffer`（6 字节），客户端读到 EOF。服务端只在客户端关闭后才清理连接 |

## 5. 练习接手修改

**故障**：“压测时偶发 `Invalid length`，且很多连接停在 CLOSE_WAIT 之外的半关闭状态。”

- **首查点**：[`codec.h` 的长度检查](https://github.com/chenshuo/muduo/blob/v2.0.2/examples/asio/chat/codec.h#L31)与 `shutdown()` 分支。确认是真坏包，还是业务代码把一次回调当一条消息而提前 `retrieve` 造成错位。
- **最小改动点**：在解析器里，非法长度分支改为 `conn->forceClose()`；或在 `shutdown()` 前停止读取。
- **受影响契约**：解析器只能消费完整帧；非法输入后连接不再交付任何消息；`onMessage` 的调用次数与消息数无关。
- **应跑的测试**：本实验的五个场景可作回归；上游示例没有针对该 codec 的单测，课程环境未运行其他测试。

**基础练习**

1. 把头改成 2 字节大端，调整场景并预测每次 `after`。
2. 增加场景：恰好 65536 字节的帧是否能通过？先预测。

**进阶练习**

1. 用 `peekInt32()` 重写长度读取，并用拆头场景验证行为不变。
2. 加一个“超时未凑齐整帧就断连”的策略，说明它需要定时器（Day 12）。

## 6. 接口与观测清单

```text
[ ] 解析器是否循环处理，且只消费完整帧？
[ ] 长度字段有上限吗？超限时连接如何关闭？
[ ] 记录了每次回调前后的 Buffer 字节数吗？
[ ] 是否用 peekInt32 等安全读法，而非强转指针？
[ ] 对半帧留存的最大时间/字节数有保护吗？
```

## 7. 自测题

<details>
<summary>点击展开答案</summary>

1. **问题**：为什么 `readFd` 要带一个栈上 `extrabuf`？
   **答案**：缓冲空间不够时一次 `readv` 也能读完，不用先 `ioctl` 查大小，也不用让每个连接常驻大缓冲。
2. **问题**：解析器发现负载没到齐，为什么不能先 `retrieve(4)`？
   **答案**：头一旦被消费，下次回调就无从得知长度，后续字节会被当成新帧头，造成错位。
3. **问题**：一次回调到了 2 帧 + 半帧，解析后 `Buffer` 剩余什么？
   **答案**：只剩那半帧，下次回调追加后继续解析。
4. **问题**：为什么不能认为每条消息对应一次 `onMessage`？
   **答案**：内核可合并或拆分字节，边界由应用协议决定。

</details>

## 8. 模式卡片

```text
模式名称：长度前缀分帧 + 未消费字节留在输入缓冲
解决什么问题：在字节流上恢复消息边界
核心机制：peek 看头；整帧到齐才 retrieve；循环处理
代价/限制：需要长度上限；坏头要关闭或停读，否则坏字节一直留着
不适用场景：无长度的文本协议（改用分隔符，如 findCRLF）
一个最小例子：code/scenarios.cpp 的 scenarioCoalesced
```

## 9. 下次预习

读 Day 11：`TcpConnection::sendInLoop` 和 `handleWrite`。带着问题：`write` 只写出一部分时，剩余字节放在哪里？高水位回调何时触发？

> 验证范围：2026-12-08 在本机 WSL2 Ubuntu 20.04（GCC 9.4.0 / CMake 3.16.3）上以 `-Wall -Wextra` 无警告构建并运行了 `code/` 的全部场景（CTest `1/1` 通过，耗时 0.01s），不依赖外部 Muduo 库或 Boost；自建的 `InputBuffer::peekInt32()` 使用 `std::memcpy` + `ntohl` 避免上游示例 `codec.h` 中 `*(int32_t*)` 的未对齐读取问题。
