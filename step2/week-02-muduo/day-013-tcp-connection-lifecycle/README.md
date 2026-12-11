---
day: "13"
week: 2
delivered_on: "2026-12-09"
title: "半关闭与连接生命周期"
tool: "Muduo v2.0.2"
source:
  - "muduo/net/TcpConnection.cc: TcpConnection::shutdown, shutdownInLoop, handleWrite, handleRead, handleClose, connectDestroyed"
  - "muduo/net/TcpServer.cc: TcpServer::removeConnection, removeConnectionInLoop"
  - "muduo/net/Channel.cc: Channel::handleEvent, disableAll, remove"
patterns:
  - "四态显式状态机约束收发与关闭时机"
  - "有积压时把 SHUT_WR 延后到 handleWrite 排空之后"
  - "connections_ 归 base loop 删改、Channel 归 I/O loop 移除"
  - "queueInLoop(connectDestroyed) + shared_ptr 让悬空任务与析构脱钩"
prerequisites:
  - "Day 08 从 TCP 回显追 Reactor"
  - "Day 09 从 accept 到 one loop per thread"
  - "Day 11 非阻塞发送、写缓冲与背压"
  - "Day 12 跨线程投递、eventfd 与定时器"
estimated_minutes: 105
primary_language: "C++20"
environment: "Linux / WSL2"
---

# Day 13 · 半关闭与连接生命周期

> `shutdown()` 只表达“本端不再发送，等写缓冲排空后发 FIN”；从收到对端 EOF 到彻底销毁连接，必须依次跨越 `handleClose()`、`base loop` 从 `connections_` 抹除、再把 `connectDestroyed()` 投递回所属 `I/O loop` 的 `doPendingFunctors()` 移除 `Channel`，由 `shared_ptr` 保证最后持有者退出后才析构。

## 0. 工程问题与运行前预测

一个 TCP 服务准备响应完最后一批数据后优雅断开连接，上线后暴露三类典型故障：

1. 调用 `conn->send(512 KiB)` 后立刻调 `conn->shutdown()`，客户端只收到一半数据就读到 EOF，剩下的数据被硬生生截断；
2. 收到对端 EOF 后在 `handleClose()` 里当场把连接从 `Poller` 删掉并销毁，只要外部队列里还有一条排队中的业务回调或跨线程任务，轻则断言崩溃，重则 UAF；
3. 忘记从 `TcpServer::connections_` 里擦除连接，fd 虽停读却永远留在进程里泄漏。

今天沿着主动 `shutdown()`、对端 EOF 和带待执行任务的连接销毁路径，回答四个问题：

1. `outputBuffer_` 还有未写出字节时调 `shutdown()`，Muduo 什么时候才真正执行 `::shutdown(fd, SHUT_WR)`？半关闭后还能继续读对端发来的数据吗？
2. 对端关闭连接（`read == 0`）后，为什么清理顺序必须横跨 `I/O loop` → `base loop` → `I/O loop`？
3. 为什么 `TcpServer::removeConnectionInLoop` 不直接在函数末尾调用 `conn->connectDestroyed()`，而一定要包一层 `ioLoop->queueInLoop(...)`？
4. 如果 `connectDestroyed()` 已经把 `Channel` 从 `epoll` 摘除，此时 `io_loop` 队列里还有一条持有 `shared_ptr<TcpConnection>` 的遗留任务，它会访问到野指针吗？

### 运行前预测

| 场景 | 操作 | 你的预测 |
|---|---|---|
| A · 积压期间半关闭 | `send(512 KiB)` 后紧跟 `shutdown()`，再 `send("REJECTED")`，随后对端发 `"from-peer-half-open"` | `"REJECTED"` 会被发送吗？服务端在 `kDisconnecting` 还能收到 `"from-peer-half-open"` 吗？什么时候发 `FIN`？ |
| B · EOF 跨线程清理 | 1 个 I/O 线程（`base_tid != io_tid`），对端收到回显后关闭 | `peer_eof`、`map_erased`、`connect_destroyed_removed`、`conn_dtor` 各在哪个线程按什么顺序执行？ |
| C · 遗留任务保活 | 对端关闭且 `connectDestroyed()` 已摘除 `Channel`，外部仍持有 `shared_ptr` 并随后往 `io_loop` 投递一条任务 | `connectDestroyed()` 返回时连接析构了吗？遗留任务里看到的状态是什么？ |

## 1. 设计背景与约束

### 1.1 TCP 半关闭与直接 `close()` 的区别

TCP 是全双工连接，读端与写端各自独立关闭：

- `::shutdown(fd, SHUT_WR)` 只关闭写方向（向对端发 `FIN`），本端内核接收通道依然敞开，仍能完整接收对端在收到 `FIN` 之前或之后发来的数据；
- `::close(fd)` 既停止收发，也直接减少内核文件描述表引用计数；若用户态写缓冲里还有没写进内核的字节，直接 `close` 或提前 `SHUT_WR` 会直接截断尾包。

因此 `TcpConnection` 需要把连接分成四个显式状态：

- `kConnecting`：刚接受连接、尚未完成 I/O 线程注册；
- `kConnected`：正常收发；
- `kDisconnecting`：业务已调用 `shutdown()`，不再接受新的 `send()`，但正在等待 `outputBuffer_` 排空再发 `FIN`，且继续正常读对端数据；
- `kDisconnected`：连接已关闭（读到 EOF 或错误），禁止一切新收发与再次关闭。

### 1.2 为什么销毁要经过两次线程切换和 `shared_ptr` 保活

`connections_` 归 `base loop` 所有，而 `Channel` 归连接所属的 `I/O loop` 所有（Day 09）。当 `I/O loop` 读到 EOF 时：

1. 不能在 `I/O loop` 直接无锁改 `base loop` 的 `connections_`；
2. `base loop` 擦除 `connections_` 中的 `shared_ptr` 后，也不能在 `base loop` 线程直接操作属于 `I/O loop` 的 `EPollPoller` 来移除 `Channel`；
3. 即使 `connectDestroyed()` 移除了 `Channel`，此刻 `EventLoop` 栈上可能正在执行 `Channel::handleEvent()`（靠 `tie_` 强引用保活），或工作队列里还有此前投递的任务——所以对象本身必须靠 `shared_ptr` 在最后一条引用离开作用域时自然析构。

## 2. 四态状态机与跨线程清理时序

```mermaid
stateDiagram-v2
    [*] --> kConnecting: newConnection()
    kConnecting --> kConnected: connectEstablished() [tie + enableReading]
    kConnected --> kDisconnecting: shutdown() [禁止新 send]
    kDisconnecting --> kDisconnecting: handleWrite() 排空后 ::shutdown(SHUT_WR)
    kConnected --> kDisconnected: handleRead() 读到 EOF / 错误
    kDisconnecting --> kDisconnected: handleRead() 读到 EOF / 错误
    kDisconnected --> [*]: map_erased -> connectDestroyed() -> ~TcpConnection()
```

### 2.1 对端 EOF 触发的跨线程清理时序

```mermaid
sequenceDiagram
    participant P as 对端 Client
    participant IO as I/O loop (IO1)
    participant CH as Channel (tie_=guard)
    participant BASE as base loop (T0)
    P->>IO: close() -> FIN
    IO->>CH: handleEvent() [guard = tie_.lock()]
    CH->>IO: handleRead() -> n == 0 -> handleClose()
    Note over IO: state = kDisconnected, channel_.disableAll()
    IO->>BASE: closeCallback_ -> removeConnection -> runInLoop
    BASE->>BASE: removeConnectionInLoop: connections_.erase(name)
    BASE->>IO: queueInLoop(connectDestroyed)
    CH-->>IO: handleEvent() 返回，guard 释放（若无其他引用则留在 queue 里那份）
    IO->>IO: doPendingFunctors() -> connectDestroyed()
    Note over IO: channel_.remove() 从 EpollPoller 抹除
    Note over IO: connectDestroyed lambda 销毁 -> 若引用计数归零 -> ~TcpConnection() close(fd)
```

### 2.2 关键边界与不变量

| 阶段 | 所在线程 | 对 `Channel` / `connections_` / `fd` 的状态要求 |
|---|---|---|
| `shutdownInLoop()` | `I/O loop` | 若 `isWriting()` 为真，**绝不**调用 `SHUT_WR`；把 `SHUT_WR` 推迟到 `handleWrite()` 把 `outputBuffer_` 清空之后 |
| `handleClose()` | `I/O loop` | `disableAll()` 立即通过 `EPOLL_CTL_DEL` 停止内核事件，但**不调 `remove()`**（仍在 `handleEvent` 内） |
| `removeConnectionInLoop()` | `base loop` | 从 `connections_` 擦除；必须以 `queueInLoop`（即使 `base == io` 也进队列）延迟执行 `connectDestroyed()` |
| `connectDestroyed()` | `I/O loop` | 断言处于 `I/O loop` 线程，调 `channel_.remove()` 彻底清理 `Poller` 映射；幂等（重入安全） |
| `~TcpConnection()` | 最后一个 `shared_ptr` 持有者退出线程 | 关闭 `fd`；`Channel::~Channel()` 断言 `!eventHandling_` 与 `!addedToLoop_` |

## 3. Muduo `v2.0.2` 源码关键路径

固定追踪 **Muduo `v2.0.2`** 的 [TcpConnection.cc](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc) 与 [TcpServer.cc](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpServer.cc)。

### 3.1 `shutdown` 与 `shutdownInLoop`：排空后再关闭写端

1. 业务调用 `TcpConnection::shutdown()` 时，仅当 `state_ == kConnected` 才把状态改为 `kDisconnecting`，并通过 `loop_->runInLoop` 调用 [`TcpConnection::shutdownInLoop`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L205)。
2. `shutdownInLoop` 判断 `if (!channel_->isWriting())` 才调用 `socket_->shutdownWrite()`（底层即 `::shutdown(fd, SHUT_WR)`）。
3. **关键细节**：`TcpConnection::send()` 检查 `state_ == kConnected` 才入队，而 `sendInLoop()` 检查的是 `state_ == kDisconnected` 才跳过！这样在业务线程顺序执行 `conn->send(big); conn->shutdown();` 时，排在前面的 `sendInLoop` 即使在执行瞬间看到 `state_` 已变成 `kDisconnecting`，依然会把 `big` 完整写出或入队，而后续新的 `send()` 调用才会被拒绝。
4. 若 `shutdownInLoop` 时还有积压，则等到 [`TcpConnection::handleWrite`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L368) 把 `outputBuffer_` 写空并 `disableWriting()` 后，再检查 `if (state_ == kDisconnecting) shutdownInLoop();` 补发 `FIN`。

### 3.2 `handleRead` EOF → `handleClose` → `removeConnectionInLoop`

1. [`TcpConnection::handleRead`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L347) 读返回 `0`（对端发送 `FIN`）时，调用 `handleClose()`。
2. `handleClose()` 把 `state_` 设为 `kDisconnected`，调用 `channel_->disableAll()`，构造局部 `TcpConnectionPtr guardThis(shared_from_this())` 防止回调期间自身被删，依次触发 `connectionCallback_(guardThis)` 和 `closeCallback_(guardThis)`。
3. `closeCallback_` 绑定到 `TcpServer::removeConnection`，它把请求切回 `base loop` 执行 [`TcpServer::removeConnectionInLoop`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpServer.cc#L100)：在 `base loop` 上 `connections_.erase(conn->name())` 移出服务器映射表，随后调用 `ioLoop->queueInLoop(std::bind(&TcpConnection::connectDestroyed, conn))`。

### 3.3 为什么必须用 `queueInLoop(connectDestroyed)` 而不是 `runInLoop`

设想单线程配置（`numThreads == 0`，`ioLoop == baseLoop`）：

- `handleClose()` → `removeConnection()` → `removeConnectionInLoop()` 全都在同一个 `Channel::handleEvent()` 调用栈上同步发生；
- 如果这里直接调 `connectDestroyed()`，就会在 `Channel::handleEventWithGuard()` 还没退出时就把 `Channel` 从 `Poller` 抹除甚至进入析构路径；
- 强制用 `queueInLoop` 把 `connectDestroyed()` 延后到本轮 `activeChannels_` 全部分发完毕后的 `doPendingFunctors()` 里执行，同时 lambda 按值捕获 `shared_ptr<TcpConnection>` 把对象生命期稳稳延续到 `connectDestroyed()` 跑完为止。

### 3.4 上游 `rg` 与测试入口

```text
rg -n "void TcpConnection::(shutdown|shutdownInLoop|handleClose|connectDestroyed)" muduo/net/TcpConnection.cc
rg -n "void TcpServer::(removeConnection|removeConnectionInLoop)" muduo/net/TcpServer.cc
```

可对照上游 [`TcpConnection.cc`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc) 与 [`TcpServer.cc`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpServer.cc) 检查状态机及 `shared_from_this()` 守卫位置。

## 4. 可迁移的设计技巧

| 技巧 | 收益 | 代价与适用边界 |
|---|---|---|
| `send()` 查 `kConnected`，`sendInLoop()` 查 `kDisconnected` | 保证 `send()` 后紧跟 `shutdown()` 不会误丢在途队列任务 | 要求队列保持 FIFO，`shutdownInLoop` 排在先前的 `sendInLoop` 之后 |
| 半关闭写端与排空解耦 | 既不错杀未发完的尾包，也不阻塞等待对端确认 | 对端若收到 `FIN` 后一直不回 `FIN`，连接会停在 `FIN_WAIT2` 直到读超时或对端关闭 |
| `queueInLoop` 延迟销毁 `Channel` | 把 `Poller` 摘除与回调栈帧完全解耦，单/多线程路径一致 | 销毁延迟到本轮事件循环末尾的 `doPendingFunctors()` |
| 外部引用只靠 `shared_ptr` 持有、回调后置校验 `state_` | 迟到的异步任务不会访问野指针，也能在进入业务前发现已断连 | 需要避免在 `Channel` 或回调里反向存 `shared_ptr` 造成循环引用 |

## 5. 反例、故障排查与变更评审练习

### 5.1 常见反例

| 看起来能简化代码的做法 | 实际问题 | 正确做法 |
|---|---|---|
| `shutdownInLoop()` 不看 `isWriting()` 直接 `::shutdown(SHUT_WR)` | `outputBuffer_` 里还没写进内核的响应全部被永久抛弃，客户端收到半截数据 | `isWriting()` 为真时跳过 `SHUT_WR`，等 `handleWrite()` 写空后再关闭 |
| 调用 `shutdown()` 后直接 `forceClose()` 或 `::close()` | 不仅截断发送，也直接抛弃对端正在半关闭窗口发来的数据 | 需要优雅半关闭用 `shutdown()`，只有超时/协议违规才用 `forceClose()` |
| `removeConnectionInLoop()` 用 `ioLoop->runInLoop(connectDestroyed)` | 0 I/O 线程时直接在 `handleEvent` 内同步调用 `connectDestroyed()`，破坏 `Channel` 生命周期不变量 | 一律用 `queueInLoop(connectDestroyed)` 延迟到本轮 `doPendingFunctors()` |
| 业务线程持有裸指针 `TcpConnection*` 投递延迟任务 | 连接提前断连并销毁后任务执行直接段错误 | 捕获 `shared_ptr`（或 `weak_ptr` 先 `lock()`）并在任务入口检查 `connected()` |

### 5.2 用现象决定第一个断点

| 线上现象 | 第一个排查点 | 期望看到的证据 |
|---|---|---|
| 服务端 `send` + `shutdown` 后客户端总少收尾包 | `TcpConnection::shutdownInLoop` 与 `handleWrite` 的 `kDisconnecting` 分支 | `shutdownInLoop` 时 `outputBuffer_` 是否非空、是否提前调了 `shutdownWrite` |
| 单线程模式下断连触发 `Channel::~Channel` 断言失败 | `TcpServer::removeConnectionInLoop` 与 `Channel::handleEvent` | `connectDestroyed` 是否误用 `runInLoop` 同步执行，或 `tie_` 未绑定 |
| 压测后 `lsof` 显示大量已断连 fd 仍打开（`CLOSE_WAIT` / 句柄泄漏） | `TcpServer::removeConnectionInLoop` 与用户持有的 `TcpConnectionPtr` | `connections_.erase()` 是否被调用，或业务容器/闭包里留了 `shared_ptr` 未释放 |
| `shutdown()` 之后对端继续发请求被当成静默忽略 | `handleRead` 与客户端半关闭认知 | `kDisconnecting` 只关写端不关读端，需确认业务是否希望在半关闭期继续回显或直接丢弃 |

### 5.3 变更评审练习

**评审提案**：一位同事为了“加快连接释放速度”，提交了两行改动：
1. 在 `shutdownInLoop()` 中去掉 `if (!channel_->isWriting())` 判断，直接调用 `::shutdown(fd_, SHUT_WR)`；
2. 在 `removeConnectionInLoop()` 中把 `ioLoop->queueInLoop(connectDestroyed)` 改成 `ioLoop->runInLoop(connectDestroyed)`。

**请回答**：
1. **这两行改动各自打破了哪条契约？**
   - 改动 1 打破了“已由 `send()` 接纳并进入 `outputBuffer_` 的数据必须发送完毕才发送 `FIN`”的契约：只要遇到慢读或大响应触发 `outputBuffer_` 积压，对端会提前收到 `FIN`，余下在用户态的字节永远送不出去。
   - 改动 2 打破了“不在 `Channel::handleEvent` 调用栈内销毁/移除正在分派的 `Channel`”的契约：在 `ioThreads == 0` 时 `ioLoop == baseLoop`，`removeConnectionInLoop` 会直接在 `handleClose()` 内部同步调用 `connectDestroyed()`。
2. **用哪个最小测试可以立刻抓出这两处错误？**
   - 改动 1：复用本课 `graceful_shutdown_drain`（发送 `512 KiB` 使 `output_bytes=491520 > 0` 后调用 `shutdown()`，对端延迟读并校验收到完整 `524,288 B` 才见 EOF）——改动后 `drained_bytes` 会远小于 `524288`。
   - 改动 2：在 `eof_order` 中把 `setThreadNum` 设为 `0` 并检查 `Channel::~Channel` 的 `!event_handling_` 断言及 `connect_destroyed_removed` 是否严格排在 `handleEvent` 退出之后。

## 6. C++20 Linux 实验与实测结果

### 6.1 模块拆分与职责

实验位于 `code/`，直接复用 Day 08（`channel.cpp`、`epoll_poller.cpp`、`event_loop.cpp`）、Day 09（`io_loop.cpp`）和 Day 11（`output_buffer.cpp`），不依赖外部 Muduo 库或 Boost，单文件均不超过 295 行：

| 文件 | 职责 |
|---|---|
| `code/lifecycle_server.hpp` / `code/lifecycle_server.cpp` | 四态 `LifecycleConn`（含 `shutdown` 排空与 `handleClose`）、`LifecycleServer` 跨线程清理与 `LifecycleLog` 线程轨迹 |
| `code/lifecycle_scenarios.hpp` / `code/lifecycle_scenarios.cpp` | 3 组确定性场景与断言：`shutdown-drain`、`eof-order`、`pending-task` |
| `code/main.cpp` | 命令行参数解析与场景分发 |

### 6.2 在系统临时目录构建并运行

在 Linux 或 WSL2 的仓库根目录运行（测试结束后通过 `trap` 自动清理临时目录）：

```bash
(
    set -eu
    build=$(mktemp -d "${TMPDIR:-/tmp}/archdesign-day013-XXXXXX")
    trap 'rm -rf -- "$build"' EXIT
    cmake -S step2/week-02-muduo/day-013-tcp-connection-lifecycle/code -B "$build"
    cmake --build "$build" --parallel 2
    cd "$build"
    ctest --output-on-failure -V
)
```

<details>
<summary>在 Windows PowerShell 中直接调用 WSL2 构建与测试</summary>

```powershell
@'
import subprocess

script = """
set -eu
build=$(mktemp -d /tmp/archdesign-day013-XXXXXX)
cleanup() { rm -rf -- "$build"; }
trap cleanup EXIT
cmake -S /mnt/d/my_project/ArchDesign/step2/week-02-muduo/day-013-tcp-connection-lifecycle/code -B "$build"
cmake --build "$build" --parallel 2
cd "$build"
ctest --output-on-failure -V
"""
res = subprocess.run(['wsl', '-e', 'bash', '-s'], input=script.encode('utf-8'))
raise SystemExit(res.returncode)
'@ | python -
```

</details>

### 6.3 实测 A · 积压期间 `shutdown()` 排空与半关闭读 (`graceful_shutdown_drain`)

- `queued_at_shutdown=491520 rejected_accepted=0 half_open_msg=from-peer-half-open state_on_msg=kDisconnecting drained_bytes=524288 saw_eof=1`
- 轨迹：`established(kConnected,out=0) -> shutdown_in_loop(kDisconnecting,out=491520) -> shutdown_write_after_drain(kDisconnecting,out=0) -> peer_eof(kDisconnecting,out=0) -> handle_close_disabled(kDisconnected,out=0) -> map_erased(kDisconnected,out=0) -> connect_destroyed_removed(kDisconnected,out=0) -> conn_dtor(kDisconnected,out=0)`

结论：调用 `shutdown()` 时 `outputBuffer_` 仍有 `491,520 B` 积压，新发起的 `send("REJECTED")` 被拒绝（`rejected_accepted=0`），但服务端在 `kDisconnecting` 期间依然成功收到对端发来的 `"from-peer-half-open"`，并在写空全部 `524,288 B` 后才调用 `SHUT_WR` 让客户端见到 EOF。

### 6.4 实测 B · 对端 EOF 跨线程摘除与销毁顺序 (`peer_eof_cleanup_order`)

| 步骤 | 所在线程 (`base_tid=1239`, `io_tid=1240`) | 关键动作 |
|---|---|---|
| 1. `peer_eof` | `io_tid=1240` | `read() == 0` 观测到对端 FIN |
| 2. `handle_close_disabled` | `io_tid=1240` | 状态置为 `kDisconnected`，`channel_.disableAll()` |
| 3. `map_erased` | `base_tid=1239` | `base_loop` 从 `connections_` 抹除，结束时 `map_size=0` |
| 4. `connect_destroyed_removed` | `io_tid=1240` | `queueInLoop` 切回 `I/O loop` 移除 `Channel` |
| 5. `conn_dtor` | `io_tid=1240` | `connectDestroyed()` lambda 释放最后 `shared_ptr`，析构关 `fd` |

### 6.5 实测 C · 遗留任务保活连接对象 (`pending_task_keeps_alive`)

- `alive_after_remove=1 late_state=kDisconnected late_send_accepted=0 expired_after_late_task=1`
- 轨迹：`established -> peer_eof -> handle_close_disabled -> map_erased -> connect_destroyed_removed -> late_task_ran(kDisconnected,out=0) -> conn_dtor`

结论：即使 `connect_destroyed_removed` 已把 `Channel` 从 `Poller` 移除，只要外层/队列任务仍持有一份 `shared_ptr`，连接就不会提前析构（`alive_after_remove=1`）；迟到任务安全读到 `kDisconnected` 并跳过 `send("late-write")`，任务结束后才触发 `conn_dtor`（`expired_after_late_task=1`）。

**验证范围**：2026-12-10 在本机 WSL2 Ubuntu 20.04（Linux 6.6.87 / GCC 9.4.0 / CMake 3.16.3）上以 `-Wall -Wextra` 无警告编译通过，CTest **3/3** 全部通过（耗时 0.01s），临时构建目录已自动清理。因实验直接调用 Linux `epoll` 与 POSIX socket，未在原生 Windows 运行。

## 7. 迁移到自己的网络服务

```text
[ ] 连接是否区分了 kConnected / kDisconnecting / kDisconnected，且 shutdown 后拒收新写但继续排空？
[ ] 业务 thread 调用 send() 后紧跟 shutdown() 时，先前入队的发送任务不会被误杀吗？
[ ] 连接映射表增删与 Channel 注册移除是否分属对应线程，销毁通过 queueInLoop 延后？
[ ] 跨线程回调是否全部持有 shared_ptr（或 weak_ptr::lock），并在入口检查连接状态？
[ ] 是否监控了半关闭滞留数（kDisconnecting 连接数）与打开文件描述符数（防泄漏）？
```

## 8. 练习

1. **基础**：在 `scenario_eof_order` 中把 `server.setThreadNum(1)` 改成 `0`，预测并核对 `map_erase_tid`、`remove_tid`、`dtor_tid` 与 `base_tid` 的关系。
2. **进阶**：在 `LifecycleConn::handleWrite()` 里注释掉 `if (state_.load() == ConnState::kDisconnecting)` 下的 `::shutdown(fd_, SHUT_WR)`，重跑 `graceful_shutdown_drain` 观察客户端 `recv()` 发生什么现象。
3. **挑战**：为处于 `kDisconnecting` 的连接增加一个 2 秒半关闭超时定时器（复用 Day 12 的 `TimerQueue`）：若对端收到 `FIN` 后长期不回 `FIN`，超时触发 `forceClose()` 回收 `fd`。

## 9. 自测题

<details>
<summary>点击展开答案</summary>

1. **为什么 `send()` 检查 `kConnected`，而 `sendInLoop()` 只过滤 `kDisconnected`？**
   **答案**：调用线程发完 `send()` 紧接着调 `shutdown()` 时，`shutdown()` 会立刻把 `state_` 改成 `kDisconnecting`；由于先前 `send()` 排入 `io_loop` 队列的 `sendInLoop` 排在 `shutdownInLoop` 前面，`sendInLoop` 允许 `kDisconnecting` 写出才能不丢那批待发数据。
2. **为什么 `removeConnectionInLoop` 不能直接调用 `connectDestroyed()`？**
   **答案**：当 `ioThreads == 0` 时，`removeConnectionInLoop` 运行在 `Channel::handleEvent()` 调用栈里；直接调用 `connectDestroyed()` 会提前把还在分派中的 `Channel` 从 `Poller` 移除。用 `queueInLoop` 可以保证在当前 `handleEvent()` 返回后再清理。
3. **`connectDestroyed()` 执行完后，`TcpConnection` 对象一定立刻析构吗？**
   **答案**：不一定。若业务队列或某个回调闭包里还存着另一份 `shared_ptr<TcpConnection>`，连接会继续安全存活直到最后一份 `shared_ptr` 释放；但由于 `Channel` 已被摘除且状态为 `kDisconnected`，它不会再收到任何 `epoll` 事件或产生新写入。

</details>

## 10. 模式卡片

| 模式 | 解决什么问题 | 代价与限制 | 不适用场景 |
|---|---|---|---|
| `kDisconnecting` 排空后 `SHUT_WR` | 优雅关闭时不截断未写出响应，同时保留半关闭读能力 | 若对端恶意不回 `FIN` 会挂在半关闭状态，需配超时兜底 | 需要瞬间强制断流止损的异常连接（改用 `forceClose` / `RST`） |
| 两段跨线程销毁 + `queueInLoop` | 保证 `connections_` 与 `Channel` 各归其主线程、不破坏回调栈帧 | 清理跨越两轮投递，需确保连接全部排空再停服务线程池 | 单连接同步阻塞短服务（可直接栈上作用域关闭） |

## 11. 下次预习

- **阅读**：Day 14 · Week 02 综合复盘：有界的多线程 TCP 回显服务（[Week 02 导读](../00-primer.md#周复盘验收)）。
- **带着问题**：当连接归属（Day 09）、长度前缀分帧（Day 10）、写缓冲与高水位上限（Day 11）、`eventfd` 跨线程调度（Day 12）和断连销毁（Day 13）全部拼在同一条请求链上时，一个慢读客户端或中途 `RST` 客户端为什么不会拖垮其他线程的健康连接，也不再泄漏 `Channel` 或内存？
