---
day: "09"
week: 2
title: "从 accept 到 one loop per thread"
tool: "Muduo"
upstream: "Muduo v2.0.2 (b55b0ac)"
delivered_on: "2026-12-05"
estimated_minutes: 100
primary_language: "C++20"
---

# Day 09 · 从 accept 到 one loop per thread

> 一句话结论：`accept` 永远发生在 base loop；`setThreadNum(n)` 只决定 `newConnection` 之后，连接的 `Channel` 注册到哪个 loop。连接一旦分配，它的注册、收包、写出和关闭都固定在这个 loop 的线程上。

## 0. 工程问题

一个回显服务上线后，某个业务回调偶尔卡 300ms。运维把 `setThreadNum` 从 0 调到 2，发现一部分客户端恢复正常，一部分仍然卡。要解释这件事，需要回答：

1. 谁调用 `accept`？谁创建 `TcpConnection`？
2. 谁把连接的 `Channel` 注册进 epoll？`onMessage` 在哪个线程执行？
3. 一次长回调会拖住哪些连接？

**先预测**：2 个 I/O 线程、依次连入 #1 #2 #3，#1 的回调睡 300ms。#2 和 #3 的回显延迟各是多少？（答案在第 5 节。）

## 1. 角色与所有权

```mermaid
flowchart LR
    subgraph T0["base loop 线程"]
        L[监听 socket] --> A["Acceptor::handleRead\naccept()"]
        A --> N["TcpServer::newConnection\n选 loop、建 TcpConnection、入 connections_"]
    end
    N -->|"getNextLoop 轮询"| P[EventLoopThreadPool]
    N -->|"ioLoop->runInLoop(connectEstablished)"| IO
    subgraph IO["所选 I/O loop 线程"]
        E["connectEstablished\nchannel_->enableReading()"] --> R["epoll 可读 → handleRead → onMessage"]
    end
```

| 对象 | 职责 | 归属线程 | 生命周期 |
|---|---|---|---|
| `Acceptor` | 监听 socket 和它的 `Channel`；可读时 `accept` | base loop | 随 `TcpServer` |
| `EventLoopThreadPool` | 持有 N 个 `EventLoopThread`，`getNextLoop` 轮询 | 只在 base loop 访问 | 随 `TcpServer` |
| `EventLoopThread` | 起线程，在线程栈上建 `EventLoop` 并 `loop()` | 自己的线程 | 析构时 `quit` + `join` |
| `connections_` | 连接名 → `shared_ptr<TcpConnection>` | **只在 base loop 读写** | 连接建立到 `removeConnectionInLoop` |
| `TcpConnection` + 它的 `Channel` | 一个连接的 socket、缓冲、回调 | 所选 I/O loop | 由 `shared_ptr` 控制 |

关键点：`connections_` 归 base loop，连接对象的 I/O 归 I/O loop。两者靠 `runInLoop` 这条投递边交接，不靠锁。

## 2. 源码路径（只追一条）

读源码固定在 [v2.0.2](https://github.com/chenshuo/muduo/tree/v2.0.2)。

1. **启动**：[`TcpServer::start`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpServer.cc#L59) 先 `threadPool_->start(cb)`，再把 `Acceptor::listen` 投递到 base loop。
2. **起 I/O 线程**：[`EventLoopThreadPool::start`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/EventLoopThreadPool.cc#L33) 对每个线程调 `startLoop()`，在条件变量上等线程里的 `EventLoop` 就绪（[`threadFunc`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/EventLoopThread.cc#L57)）。`numThreads_ == 0` 时不起线程，把 `cb` 直接用在 base loop 上。
3. **接收**：[`Acceptor::handleRead`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/Acceptor.cc#L55) 在 base loop 里调用 `accept`，成功后调 `newConnectionCallback_`；这里一次只接收一个连接（源码里有 `FIXME loop until no more`）。
4. **分配**：[`TcpServer::newConnection`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpServer.cc#L71) 先 `assertInLoopThread`，再 [`getNextLoop`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/EventLoopThreadPool.cc#L54)：线程池为空返回 base loop，否则轮询。随后构造 `TcpConnection(ioLoop, …)`、放进 `connections_`、设置回调。
5. **交接**：`ioLoop->runInLoop(connectEstablished)`（[TcpServer.cc#L97](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpServer.cc#L97)）。目标 loop 不是当前线程时走 `queueInLoop` 并唤醒；是当前线程（0 个 I/O 线程）时直接同步调用。
6. **注册**：[`connectEstablished`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L323) 在 I/O loop 里 `setState(kConnected)`、`channel_->tie(shared_from_this())`、`enableReading()`，再调用连接回调。从这一刻起，`epoll_wait` 才会报告这条连接的可读事件。
7. **收包**：该 loop 的 `epoll_wait` 返回后，经 `Channel::handleEvent` 进入 [`TcpConnection::handleRead`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L347)，最后调用 `onMessage`。

```mermaid
sequenceDiagram
    participant C as 客户端
    participant B as base loop (T0)
    participant I as I/O loop (IOk)
    C->>B: SYN/ACK 完成，监听 fd 可读
    B->>B: Acceptor::handleRead → accept
    B->>B: newConnection: getNextLoop, new TcpConnection, connections_[name]
    B-->>I: runInLoop(connectEstablished)（queueInLoop + eventfd 唤醒）
    I->>I: connectEstablished: tie + enableReading + 连接回调
    C->>I: 发送数据
    I->>I: epoll_wait → handleRead → onMessage
```

### 不变量

- `accept`、`newConnection`、`connections_` 的修改只在 base loop。
- 一条 `TcpConnection` 的 `Channel` 只在它的 `ioLoop` 里增删和分发。
- `TcpConnection` 构造在 base loop、首次使用在 I/O loop，所以中间必须靠 `runInLoop` 的队列发布（队列有互斥锁，提供 happens-before）。

## 3. 可迁移的做法

1. **单一所有者线程**：把状态绑定到一个 loop，跨线程只投递任务，不共享可变状态。
2. **接收与处理分离**：`accept` 很轻，放在固定线程；重活放在 I/O loop。
3. **同步与异步用同一接口**：`runInLoop` 在本线程直接执行，跨线程才入队，因此 0 线程配置不需要特殊分支。
4. **轮询分配只看连接数**：简单可预测，但不感知负载（见第 4 节）。
5. **用 `tie` 延长生命周期**：回调期间 `Channel` 持有连接的强引用，Day 13 展开。

## 4. 反例与边界

| 看起来对的做法 | 实际问题 | 更好的做法 |
|---|---|---|
| “开了 2 个 I/O 线程，慢回调只影响一个连接” | 轮询下同一 loop 上有多条连接，它们都被拖住 | 业务耗时工作放到独立线程池，回调只负责投递 |
| “`accept` 并行，所以并发连接数更高” | 只有一个 base loop `accept`，一次一个（`FIXME loop until no more`） | 连接洪峰时压测 accept 吞吐；多进程/`SO_REUSEPORT` 另议 |
| “在 `newConnection` 里直接 `conn->send`” | 此时在 base loop，`Channel` 还没注册到 I/O loop | 在连接回调里发送，它在 `connectEstablished` 后、I/O loop 里执行 |
| “在 `onMessage` 里访问 `connections_`” | `connections_` 属于 base loop，I/O 线程读它是数据竞争 | 通过 `runInLoop` 回 base loop |

**压力下会发生什么**

- 连接洪峰：base loop 排队 `accept`，队列满后由内核 backlog 兜底，新连接建立变慢。
- `EMFILE`：`Acceptor` 用预留的 idle fd 做保护，避免监听 fd 一直可读而空转。
- 长回调：阻塞所在 loop 的所有连接，也包括该 loop 上的定时器与跨线程投递。

## 5. 实验：自建主从 Reactor 观察线程归属

[`code/`](code/) 不依赖外部 Muduo 库或 Boost，直接复用 Day 08 的 `epoll` Reactor，在本地实现了 `IoLoop`（`eventfd` 跨线程唤醒）、`IoLoopThreadPool`（轮询分配 I/O 线程）和 `MiniTcpServer` / `MiniTcpConnection`（accept 与连接生命周期分离）。

| 文件 | 职责 |
|---|---|
| [`io_loop.hpp`](code/io_loop.hpp) / [`io_loop.cpp`](code/io_loop.cpp) | `IoLoop`（封装 Day 08 `EventLoop` + `eventfd` 队列唤醒）、`IoLoopThread`、`IoLoopThreadPool` 轮询调度与 `syscall(SYS_gettid)` |
| [`mini_tcp_server.hpp`](code/mini_tcp_server.hpp) / [`mini_tcp_server.cpp`](code/mini_tcp_server.cpp) | `MiniTcpServer`（base loop 上 `accept4` 与 `connections_` 表）和 `MiniTcpConnection`（I/O loop 上收发、写缓冲与关闭清理） |
| [`lab_server.cpp`](code/lab_server.cpp) | 组装 `IoLoop` / `MiniTcpServer`，在 `accept`、建立、收包、关闭时向 `Recorder` 记录真实线程 tid |
| [`recorder.cpp`](code/recorder.cpp) | 线程安全的事件记录：`kind / conn / tid` |
| [`client.cpp`](code/client.cpp) | 阻塞式回环客户端，并计时 |
| [`scenarios.cpp`](code/scenarios.cpp) | 两个场景及断言 |
| [`main.cpp`](code/main.cpp) | 编排 |

**运行**（Linux / WSL2，只需 `g++`、`cmake`，不依赖 Boost 或上游构建；全部在临时目录构建并自动清理）

```bash
(
  set -eu
  build=$(mktemp -d "${TMPDIR:-/tmp}/archdesign-day009-XXXXXX")
  trap 'rm -rf -- "$build"' EXIT
  cmake -S step2/week-02-muduo/day-009-accept-and-io-loops/code -B "$build"
  cmake --build "$build" --parallel 2
  cd "$build"
  ctest --output-on-failure -V
)
```

**实测输出**（WSL2 Ubuntu 20.04、GCC 9.4.0、CMake 3.16.3，CTest `1/1` 通过；延迟取自一次运行，略有抖动）

```text
== I/O 线程数 = 0, 连接数 = 3 ==
base loop 线程 = T0；I/O loop 线程 = (无，I/O 也在 T0)
conn   accept   established  message
#1     T0       T0           T0
#2     T0       T0           T0
#3     T0       T0           T0
OK

== I/O 线程数 = 2, 连接数 = 4 ==
base loop 线程 = T0；I/O loop 线程 = IO1 IO2
conn   accept   established  message
#1     T0       IO1          IO1
#2     T0       IO2          IO2
#3     T0       IO1          IO1
#4     T0       IO2          IO2
OK

== 阻塞场景: I/O 线程数 = 0；#1 回调睡 300ms ==
连接 #2 回显延迟 = 300 ms, 连接 #3 回显延迟 = 300 ms
OK

== 阻塞场景: I/O 线程数 = 2；#1 回调睡 300ms ==
连接 #2 回显延迟 = 0 ms, 连接 #3 回显延迟 = 300 ms
OK

== 阻塞场景: I/O 线程数 = 4；#1 回调睡 300ms ==
连接 #2 回显延迟 = 0 ms, 连接 #3 回显延迟 = 0 ms
OK

ALL SCENARIOS PASSED
```

| 实验 | 对应上游分支 | 结论 |
|---|---|---|
| 0 线程 | `getNextLoop` 返回 `baseLoop_` | 三个事件同线程，`runInLoop` 同步执行 |
| 2 线程 | 轮询 `loops_[next_]` | `accept` 在 T0，其余在 IO1/IO2，奇偶连接分配；同一连接的两次收包线程不变 |
| 阻塞 + 2 线程 | #1 与 #3 同一个 loop | #3 被拖 ~300ms，#2 不受影响（**预测答案**） |

## 6. 练习接手修改

**故障**：“线上 8 个 I/O 线程，某条连接的回调偶发 500ms，同 loop 上的其他连接延迟上升。”

- **首查点**：确认连接归属——在 `TcpServer::newConnection`（[L71](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpServer.cc#L71)）的日志里用连接名和线程 id 对照；再用 `EventLoop` 的 `eventHandling_`/长回调耗时定位。
- **最小改动点**：把耗时逻辑移出 `onMessage`，用业务线程池处理，结果通过 `conn->getLoop()->runInLoop` 回 I/O loop 发送。**不要**改 `getNextLoop`。
- **受影响契约**：回调必须短；跨线程持有连接要用 `shared_ptr`，发送前确认仍 `connected()`。
- **应跑的测试**：上游没有直接覆盖线程归属的测试。可用本实验的两个场景作回归；并运行 `EventLoopThreadPool` 相关示例，如 `muduo/net/tests` 里的 `EventLoopThreadPool_unittest`，需 `-DMUDUO_BUILD_EXAMPLES=ON`，课程环境未实测。

**基础练习**

1. 把 `scenarioOwnership(2, 4)` 改成 3 个 I/O 线程、7 个连接，写出预期的分配表后再运行。
2. 在 `threadInitCallback` 里给线程加一个名字，输出在记录中。

**进阶练习**

1. 实现“最少连接”分配策略：在 `newConnection` 前统计每个 loop 上的连接数。说明为什么这需要原子计数或回到 I/O loop 里统计。
2. 添加场景：并发 200 个连接，测量 `accept` 到 `established` 的延迟分布。

## 7. 接口与观测清单

```text
[ ] 每个回调属于哪个 loop？是否在文档里写明
[ ] 回调里有没有阻塞调用（磁盘、锁、同步 RPC）？
[ ] 跨线程访问连接时是否持有 shared_ptr 并检查 connected()？
[ ] 是否记录连接名、所属线程 id、事件循环耗时？
[ ] 能否在测试里注入慢回调并验证影响范围？
```

## 8. 自测题

<details>
<summary>点击展开答案</summary>

1. **问题**：`setThreadNum(0)` 时，`connectEstablished` 为何不需要唤醒？
   **答案**：`ioLoop` 就是 base loop，`runInLoop` 发现已在 loop 线程，直接执行。
2. **问题**：为什么 `connections_` 没有锁？
   **答案**：所有访问都在 base loop（`newConnection`、`removeConnectionInLoop`、析构），I/O 线程通过 `runInLoop` 回来修改。
3. **问题**：2 个 I/O 线程、连接 #1~#4，#2 的回调阻塞时，谁受影响？
   **答案**：IO2 上的 #2 和 #4；#1、#3 在 IO1，不受影响。
4. **问题**：为什么在 `newConnection` 里直接 `send` 不可靠？
   **答案**：当前线程是 base loop，而连接属于 `ioLoop`；`Channel` 尚未注册，且跨线程直接操作违反所有权。

</details>

## 9. 模式卡片

```text
模式名称：One loop per thread + 主从 Reactor
解决什么问题：用少量线程处理大量连接，同时避免连接状态加锁
核心机制：base loop 负责 accept；连接分配给固定 I/O loop；跨线程只靠 runInLoop 投递
代价/限制：轮询不感知负载；长回调拖住同 loop 上所有连接；accept 为单线程
不适用场景：重 CPU 或阻塞型业务，应拆出业务线程池
一个最小例子：code/ 中 scenarioBlockedLoop(2)
```

## 10. 下次预习

读 Day 10：`Buffer::readFd` 和 chat 示例的 `LengthHeaderCodec`。带着问题：TCP 一次回调只来了半个帧头，字节留在哪里？

> 验证范围：2026-12-08 在本机 WSL2 Ubuntu 20.04（GCC 9.4.0 / CMake 3.16.3）上以 `-Wall -Wextra` 无警告构建并运行了 `code/` 的全部场景（CTest `1/1` 通过，耗时 0.91s）；上游自带测试未运行。实验直接复用 [Day 08](../day-008-reactor-echo/README.md) 的 `epoll` Reactor，不依赖外部 Muduo 库或 Boost。
