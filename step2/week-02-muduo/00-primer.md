---
week: 2
theme: "Muduo C++ 网络库"
days: "08–14"
status: ready
---

# Week 02 入门 · Muduo C++ 网络库

从一个 TCP 回显服务开始。客户端 A 正常读回显，客户端 B 发完一条消息后暂时停读。如果 B 的回复还没发完，服务端要记下剩余字节，并继续处理 A 的连接。本周沿着这个场景，学习 Linux TCP 服务怎样等待事件、分配连接、处理积压和清理状态。

阅读固定使用 Muduo `v2.0.2`（`b55b0ac`）。上游使用 C++11，课程实验使用 C++20，在 Linux 或 WSL2 上运行。可以先回顾 Step 1 的事件循环，进 Week 03 时再用 Muduo 的线程与连接归属对照 NGINX 的 worker 和连接管理。 [Muduo v2.0.2](https://github.com/chenshuo/muduo/releases/tag/v2.0.2) · [Step 1 · Redis 事件循环](../../step1/week-01-foundations/day-002-redis-event-loop/README.md)

## 先画一条连接的收发路径

```mermaid
flowchart LR
    A[客户端发起连接] --> B[base loop 的 Acceptor]
    B --> C[选择连接所属 I/O loop]
    C --> D[注册连接的 Channel]
    E[客户端发送字节] --> F[epoll 报告连接可读]
    D --> F
    F --> G[EventLoop 分发给 Channel]
    G --> H[TcpConnection 读入 Buffer]
    H --> I[业务回调读取字节并回复]
    I --> J[尝试写入 socket]
    J -->|有剩余字节| K[存入输出缓冲并等待可写]
    K --> L[写回调继续发送]
```

`simple_echo` 默认在同一个线程接收连接和处理 I/O。给 `TcpServer` 配置 I/O 线程后，base loop 继续负责监听与接收连接，新连接交给选中的 I/O loop。读写回调在连接所属的 loop 执行。画图时给每个箭头标上线程，重点看 `TcpServer::newConnection` 何时把连接交出去。 [Echo 入口](https://github.com/chenshuo/muduo/blob/v2.0.2/examples/simple/echo/main.cc) · [TcpServer](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpServer.cc#L71) · [I/O loop 选择](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/EventLoopThreadPool.cc#L54)

## 按七个问题读源码

| 单元 | 读完能解释什么 | 从哪里开始 |
|---|---|---|
| Day 08 · Reactor | socket 变得可读以后，`Poller`、`EventLoop` 和 `Channel` 各做什么？ | 从回显的 `onMessage` 逆向找分发器，再顺着跑一次。 [Echo 回调](https://github.com/chenshuo/muduo/blob/v2.0.2/examples/simple/echo/echo.cc#L34) · [EventLoop](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/EventLoop.cc#L103) · [EPollPoller](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/poller/EPollPoller.cc#L55) · [Channel](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/Channel.cc#L66) |
| Day 09 · I/O 线程 | 谁负责 `accept`，谁注册连接的 `Channel`，谁调用 `onMessage`？ | 从 `Acceptor::handleRead` 走到 `TcpServer::newConnection` 和 `TcpConnection::connectEstablished`。 [Acceptor](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/Acceptor.cc#L55) · [TcpServer](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpServer.cc#L71) · [连接注册](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L323) |
| Day 10 · 分帧 | TCP 按字节交付，长度前缀解析器如何处理半帧和连续多帧？ | 从 `Buffer::readFd` 看字节如何进入用户态，再读 chat 示例的 `LengthHeaderCodec`。 [Buffer](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/Buffer.cc#L25) · [长度前缀解析器](https://github.com/chenshuo/muduo/blob/v2.0.2/examples/asio/chat/codec.h) |
| Day 11 · 写入与背压 | 写入只能推进一部分时，剩余字节在哪？高水位通知何时出现，应用如何限制积压？ | 同时读 `sendInLoop` 入队和 `handleWrite` 排空两条路径。 [发送](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L139) · [写回调](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L368) |
| Day 12 · 唤醒与定时 | 其他线程怎样把任务交给 I/O loop？长回调怎样影响定时器？ | 追踪 `runInLoop`、`queueInLoop` 到 `eventfd` 唤醒，再看 `TimerQueue` 如何用 `timerfd` 到期通知。 [任务投递](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/EventLoop.cc#L148) · [TimerQueue](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TimerQueue.cc#L116) |
| Day 13 · 关闭与清理 | 服务端排空后关闭写端和读到对端 EOF，分别经过哪些状态？谁负责从连接表和 Poller 移除状态？ | 对照 `shutdownInLoop`、`handleRead` 和 `removeConnectionInLoop`，标出回调期间的强引用。 [关闭写端](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L205) · [EOF 分支](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L347) · [连接清理](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpServer.cc#L100) |
| Day 14 · 综合实验 | 如何让一个慢读或中途断开的客户端只影响自己的连接？ | 用带长度前缀和发送预算的多线程回显服务复盘。 [每日实验与验收](../ROADMAP.md#w2--muduo) |

## 先在 Linux 或 WSL2 跑通官方回显

Ubuntu 上准备 `g++`、`cmake`、`make`、`git`、`libboost-dev` 和 `python3`，可以用 `sudo apt install g++ cmake make git libboost-dev python3` 安装。第一个终端运行下面的命令。示例的端口是 `2007`，临时源码中的 `true` 把监听限定在回环地址。验证完按 `Ctrl+C` 结束服务，子 Shell 退出后清理临时目录。

```bash
(
  set -e
  muduo_tmp=$(mktemp -d)
  trap 'rm -rf -- "$muduo_tmp"' EXIT
  git clone --depth 1 --branch v2.0.2 https://github.com/chenshuo/muduo.git "$muduo_tmp/src"
  sed -i 's/InetAddress listenAddr(2007);/InetAddress listenAddr(2007, true);/' \
    "$muduo_tmp/src/examples/simple/echo/main.cc"
  cmake -S "$muduo_tmp/src" -B "$muduo_tmp/build" -DMUDUO_BUILD_EXAMPLES=ON
  cmake --build "$muduo_tmp/build" --target simple_echo --parallel 4
  "$muduo_tmp/build/bin/simple_echo"
)
```

服务启动后，在同一个 Linux 或 WSL2 环境的第二个终端发送两组数据。检查回显字节是否一致，观察第一终端的连接建立、收到数据和断开日志。一次发送可能对应多次回调，客户端按预期的总字节数读取。

```bash
python3 - <<'PY'
import socket

with socket.create_connection(("127.0.0.1", 2007), timeout=3) as client:
    with client.makefile("rb") as incoming:
        for payload in (b"muduo\n", b"first\x00second\n" * 512):
            client.sendall(payload)
            assert incoming.read(len(payload)) == payload
            print(f"echo OK: {len(payload)} bytes")
PY
```

在 WSL2 Ubuntu 24.04 上用 GCC 13.3、CMake 3.28 和 Boost 1.83 构建并运行了 `simple_echo`，6 字节文本和 6656 字节含 NUL 的数据都逐字节匹配。

## 周复盘验收

- **正确收发。** 拆开帧头或负载、连续发送多个帧。断言完整消息按顺序回显，未收齐的消息留在输入缓冲。
- **控制积压。** 对照正常读与慢读，观测输出缓冲峰值和高水位回调，再验证应用设置的发送上限及其处理策略。记录同时连接的正常客户端是否还能收到回显。
- **断连后完成清理。** 在发送未排空时断开一条连接，检查它何时从连接表和 Poller 移除。用连接名、线程 ID 和待发送字节数区分在哪个阶段停住。

接下来进入 Day 08，拿着这次回显从 `epoll_wait` 追到 `onMessage`，并比较空闲连接和有数据到达时的分发。 [Step 2 路线图](../ROADMAP.md#w2--muduo)
