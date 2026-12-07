---
day: "08"
delivered_on: "2026-12-04"
title: "从 TCP 回显追 Reactor"
tool: "Muduo v2.0.2"
source:
  - "examples/simple/echo/echo.cc: EchoServer::onMessage"
  - "muduo/net/EventLoop.cc: EventLoop::loop"
  - "muduo/net/poller/EPollPoller.cc: EPollPoller::poll, fillActiveChannels, updateChannel, removeChannel"
  - "muduo/net/Channel.cc: Channel::handleEvent, Channel::handleEventWithGuard"
  - "muduo/net/TcpConnection.cc: TcpConnection::connectEstablished, handleRead, handleClose"
patterns:
  - "事件就绪与业务回调分离"
  - "Level-Triggered 就绪驱动与显式撤回关注"
  - "Poller 三态索引管理内核注册"
  - "weak_ptr tie 守卫回调期对象生命期"
prerequisites:
  - "Week 02 Muduo 导读"
  - "Step 1 Day 02 Redis 事件循环"
estimated_minutes: 105
primary_language: "C++20"
environment: "Linux / WSL2"
---

# Day 08 · 从 TCP 回显追 Reactor

> 一条连接到来后，`epoll_wait` 只返回真正就绪的 fd；`Channel::tie_` 用一次 `weak_ptr::lock()` 保护回调期间的连接对象，而 Level-Triggered 语义要求读回调必须消费缓冲或主动撤回关注事件。

## 0. 本次问题

线上一个基于 Reactor 的 TCP 回显服务同时挂着数百条空闲长连接。某天发布后同时出现两个疑问和现象：

1. 客户端每晚只有几条发包，其余几百条连接长时间静默，空闲连接是否每次 `epoll_wait` 都会被扫描并触发一次空回调？
2. 一条连接收到 4 字节数据后，新的业务分支因条件不满足提前 `return`，没有把内核接收缓冲读空，整个 I/O 线程的 CPU 瞬间飙升到 100%。

带着一次 `epoll_wait` 返回到 `EchoServer::onMessage` 再到连接释放的完整路径，今天回答四个问题：

1. 空闲连接和活跃连接同时注册在同一个 `epoll` 实例里，`epoll_wait` 和 `Channel::handleEvent` 分别会碰谁？
2. 为什么 Muduo 采用 `epoll` 默认的 Level-Triggered（水平触发）而不是 Edge-Triggered，不读走数据会发生什么？
3. 暂时不想处理某条连接的可读事件时，调用 `disableReading()` 会发生什么系统调用，未读字节会丢吗？
4. 如果对端发来 FIN 触发 `handleRead()`，回调里直接把连接从服务器连接表抹掉，为什么后续 `handleEventWithGuard()` 退出过程不会 Use-After-Free？

## 0.5 运行前预测

先在纸上推演下面四个小场景，再和第 6 节的实测输出核对：

| 场景 | 现象或操作 | 你的预测 |
|---|---|---|
| A · 空闲 vs 活跃 | 两条连接都注册了 `POLLIN`，只有 B 发送 14 字节 | 第一轮无数据时 `ready` 应为多少？第二轮 A 的 `handle_count` 应为多少？ |
| B · LT 未读缓冲 | 收到 4 字节 `"ping"`，回调故意不调用 `::read()` | 连续 `runOnce` 三次会唤醒几次？`disableReading()` 后还会唤醒吗？ |
| C · 再开读事件 | 紧接着调用 `enableReading()` 并完整 `::read()` | 先前留在内核接收缓冲里的 `"ping"` 还能读回来并回显吗？ |
| D · 回调内自毁 | 收到 EOF 后，回调当场从 `sessions` map 擦除唯一的外部 `shared_ptr` | `Session` 析构函数发生在回调内 `erase()` 时，还是 `handleEvent()` 返回时？ |

## 1. 设计背景与约束

### 1.1 为什么用 `epoll` 而不是一连接一线程或 `poll` 线性扫描

如果每条 TCP 连接独占一个阻塞线程，上万条空闲长连接会把大部分内存和调度预算花在休眠线程栈与上下文切换上。把所有非阻塞 socket 收敛到单线程循环里，若使用 `select`/`poll`，每次循环仍需把全部 `fd` 数组从用户态拷进内核态并线性扫描；而 `epoll` 通过 `epoll_ctl` 在内核维护就绪关注表，`epoll_wait` 只把活跃事件写回 `events_` 数组，单轮分派成本只和活跃连接数成正比，与空闲连接总数解耦。

### 1.2 为什么 Muduo 选用 Level-Triggered (LT)

Muduo 明确采用 Linux `epoll` 默认的 LT 模式，而非 `EPOLLET`（ET）模式：

| 维度 | Level-Triggered (LT，Muduo 采用) | Edge-Triggered (ET) |
|---|---|---|
| 通知条件 | 只要接收缓冲非空（或发送缓冲未满），每次 `epoll_wait` 都会通知 | 仅在状态变化沿通知一次 |
| 读路径负担 | 一次 `read` 就能推进并把缓冲交给用户态 `Buffer`，不会因少读一次而饿死 | 必须循环 `read` 到 `EAGAIN`，且需额外防单连接饿死其他连接 |
| 写路径控制 | 写缓冲空时必须 `disableWriting()` 撤掉 `EPOLLOUT`，否则立即空转 | 只需注册一次，但仍要小心短写与再次触发条件 |
| 低延迟 | 传统优势：单次系统调用后直接处理，不强迫额外一次 `EAGAIN` 空读 | 必须多做一次读到 `EAGAIN` 的调用 |

LT 的硬约束很清楚：**只要某个已关注的事件仍处于就绪状态，就必须在本次回调消费掉（例如读走接收缓冲或处理 EOF），或者显式取消该事件掩码（如 `disableReading()` / `disableWriting()`）**，否则下一轮 `epoll_wait` 会立刻返回并形成 busy loop。

### 1.3 从入口定位核心模块

阅读版本固定为 **Muduo `v2.0.2`**。接到「回显不触发」或「I/O 线程 CPU 100%」的问题时，按下面四层缩小范围：

| 模块 | 职责与源码位置 | 排查时看什么 |
|---|---|---|
| `EchoServer` | 业务回调注册与收到数据后回写。[Echo 回调](https://github.com/chenshuo/muduo/blob/v2.0.2/examples/simple/echo/echo.cc#L34) | `onMessage` 是否把 `Buffer` 取走并回写，是否忘记消费数据 |
| `EventLoop` | 事件循环调度、持有一个 `Poller`、遍历活跃 `Channel`。[EventLoop::loop](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/EventLoop.cc#L103) | 每轮 `poll` 返回多少个活跃通道、`iteration_` 是否高频空转 |
| `EPollPoller` | 封装 `epoll_create1/ctl/wait`，维护 `fd -> Channel*` 映射与三态索引。[EPollPoller::poll](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/poller/EPollPoller.cc#L55) | `events_` 扩容情况、`updateChannel` 调的是 `ADD`/`MOD` 还是 `DEL` |
| `Channel` & `TcpConnection` | `Channel` 分发单一 `fd` 的读写/错误/关闭回调并持 `tie_`；`TcpConnection` 拥有 `Channel` 并操作 socket 读写。[Channel::handleEvent](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/Channel.cc#L66) · [TcpConnection::handleRead](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L347) | `events_` 掩码、`revents_` 实际触发位、`tie_` 守卫与 `readFd` 返回值 |

## 2. 架构、状态与所有权

```mermaid
flowchart LR
    K[内核 socket 就绪队列] -->|epoll_wait 拷贝就绪事件| P[EPollPoller::poll]
    P -->|fillActiveChannels 设置 revents| L[EventLoop::loop]
    L -->|逐个遍历 activeChannels_| C[Channel::handleEvent]
    C -->|tie_.lock 成功| G[Channel::handleEventWithGuard]
    G -->|POLLIN / POLLPRI / POLLRDHUP| R[TcpConnection::handleRead]
    R -->|readFd > 0| M[EchoServer::onMessage]
    R -->|readFd == 0| CL[TcpConnection::handleClose]
    CL -->|disableAll + removeChannel| P
    C -.tie_.lock 失败.-> SK[跳过回调，避免 UAF]
```

### 2.1 状态所有权：谁拥有 `Channel`，谁只借用指针

理解 Muduo 生命周期安全的关键在于分清**所有权**与**非拥有引用**：

| 对象 | 实际持有者 | `EventLoop` / `EPollPoller` 持有什么 | 销毁时机与前置条件 |
|---|---|---|---|
| `Channel` | `TcpConnection` 通过 `std::unique_ptr<Channel>` 独占拥有 | 仅保存裸指针 `Channel*`（`channels_` map 与 `activeChannels_`，并写入 `epoll_event.data.ptr`） | 必须先 `disableAll()` 再 `remove()`（从 `epoll` 与 `channels_` 摘除），且不能在 `eventHandling_` 为真时析构 |
| `TcpConnection` | `TcpServer::connections_` 持有一份 `shared_ptr<TcpConnection>` | `Channel::tie_` 仅持有 `std::weak_ptr<void>` | 即使关闭路径在回调中把 map 中的 `shared_ptr` 删掉，只要 `handleEvent()` 栈上的 `guard` 还活着，对象就不会析构 |
| `fd` (socket) | `TcpConnection` 内部的 `Socket` RAII 对象 | `Channel` 只记录整数 `fd_`，析构时**不关闭** `fd` | 在 `TcpConnection` 析构时由 `Socket::~Socket()` 关闭 |

### 2.2 `EPollPoller` 中的三态索引流转

`Channel::index_` 用来让 `EPollPoller` 区分一个 `Channel` 当前是否已注册到内核红黑树，从而决定 `epoll_ctl` 的操作码：

| 当前 `index_` | 触发动作 | 事件掩码 condition | 执行的 `epoll_ctl` | 迁移后 `index_` |
|---|---|---|---|---|
| `kNew` (-1) | `updateChannel()` | 任意非零事件（如 `enableReading()`） | 插入 `channels_[fd]`，执行 `EPOLL_CTL_ADD` | `kAdded` (1) |
| `kAdded` (1) | `updateChannel()` | `isNoneEvent()` 为假（仍关注读或写） | 执行 `EPOLL_CTL_MOD` | `kAdded` (1) |
| `kAdded` (1) | `updateChannel()` | `isNoneEvent()` 为真（`disableAll()` 或撤走最后事件） | 执行 `EPOLL_CTL_DEL`（保留在 `channels_`） | `kDeleted` (2) |
| `kDeleted` (2) | `updateChannel()` | 重新开启事件（如 `enableReading()`） | 从 `channels_` 找回，执行 `EPOLL_CTL_ADD` | `kAdded` (1) |
| `kAdded` / `kDeleted` | `removeChannel()` | 断言 `isNoneEvent()` | 从 `channels_` 抹除；若曾是 `kAdded` 则 `EPOLL_CTL_DEL` | `kNew` (-1) |

保留 `kDeleted` 状态的意义在于：连接暂时屏蔽读/写事件时（比如流量背压暂停读），不用销毁并重建 `channels_` 映射项，下次恢复关注直接 `EPOLL_CTL_ADD` 即可。

### 2.3 一次回显与断连时序

```mermaid
sequenceDiagram
    participant C as Client
    participant K as Kernel epoll
    participant P as EPollPoller
    participant L as EventLoop
    participant CH as Channel
    participant CONN as TcpConnection
    C->>K: send("hello")
    L->>P: poll(timeout)
    P->>K: epoll_wait(...)
    K-->>P: [fd: EPOLLIN, data.ptr=CH]
    P->>CH: set_revents(EPOLLIN)
    L->>CH: handleEvent()
    CH->>CH: guard = tie_.lock()
    CH->>CONN: readCallback_() -> handleRead()
    CONN->>C: messageCallback_() -> send("hello")
    C->>K: close() -> FIN
    L->>P: poll(timeout)
    K-->>P: [fd: EPOLLIN]
    L->>CH: handleEvent() (guard = tie_.lock())
    CH->>CONN: handleRead() -> read == 0 -> handleClose()
    CONN->>CH: disableAll() & remove()
    CONN->>CONN: 从连接表 erase(shared_ptr)
    Note over CH,CONN: 此时 guard 仍持有强引用，Session/Conn 未析构
    CH-->>L: handleEvent() 返回，guard 释放，Conn 安全析构
```

## 3. Muduo `v2.0.2` 源码关键路径

从 `examples/simple/echo/echo.cc` 的业务回调逆向接通 `EventLoop -> EPollPoller -> Channel -> TcpConnection`。

### 3.1 回调何时挂上，连接何时进 `epoll`

在 `TcpServer::newConnection` 创建 `TcpConnection` 并注册用户的 `messageCallback_` 后，通过 `queueInLoop` 在连接所属 I/O 线程执行 `TcpConnection::connectEstablished`。该函数先把状态设为 `kConnected`，紧接着调用 `channel_->tie(shared_from_this())` 建立弱引用绑定，最后调用 `channel_->enableReading()` 把 `POLLIN | POLLPRI` 写入内核 `epoll` 红黑树。[TcpServer](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpServer.cc#L71) · [连接建立](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L323)

### 3.2 `EventLoop::loop()` 驱动单轮循环

`EventLoop::loop` 首先校验必须在创建线程内运行（`assertInLoopThread()`），随后在 `while (!quit_)` 中固定执行三步：

1. 清空 `activeChannels_`，调用 `poller_->poll(kPollTimeMs, &activeChannels_)` 阻塞等待事件或超时；
2. 置 `eventHandling_ = true`，逐个调用 `currentActiveChannel_->handleEvent(pollReturnTime_)`；
3. 置 `eventHandling_ = false`，执行 `doPendingFunctors()` 处理跨线程投递的任务（比如在关闭连接尾部延迟执行的 `connectDestroyed`）。[EventLoop 主循环](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/EventLoop.cc#L103)

### 3.3 `EPollPoller::poll` 与 `fillActiveChannels`

`EPollPoller::poll` 把预分配的 `events_` 缓冲区传给 `::epoll_wait`。当返回 `numEvents > 0` 时，调用 `fillActiveChannels` 遍历前 `numEvents` 项，直接从 `events_[i].data.ptr` 还原 `Channel*`，写入 `channel->set_revents(events_[i].events)` 并压入 `activeChannels_`。如果本次把 `events_` 填满了（`numEvents == events_.size()`），将 `events_` 容量翻倍，保证高并发下不需要重新配置即可容纳更多就绪 fd。[EPollPoller::poll](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/poller/EPollPoller.cc#L55) · [EPollPoller.cc](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/poller/EPollPoller.cc)

### 3.4 `Channel::handleEvent` 的生命期守卫与位掩码顺序

Muduo 在 `EPollPoller.cc` 里用一组 `static_assert` 确保 `EPOLLIN == POLLIN` 等标志位数值完全一致，使 `Channel` 可以只依赖 `POLL*` 跨 `poll`/`epoll` 后端复用。[Channel::handleEvent](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/Channel.cc#L66)

进入 `handleEvent` 时：若 `tied_` 为真，先调用 `guard = tie_.lock()`；只有升级为有效 `shared_ptr` 才进入 `handleEventWithGuard`。`handleEventWithGuard` 按固定顺序检查 `revents_`：

1. `(revents_ & POLLHUP) && !(revents_ & POLLIN)` → `closeCallback_()`（仅在无可读数据时才直接走挂断，防止丢掉内核里残留的最后几字节）；
2. `revents_ & (POLLERR | POLLNVAL)` → `errorCallback_()`；
3. `revents_ & (POLLIN | POLLPRI | POLLRDHUP)` → `readCallback_()`；
4. `revents_ & POLLOUT` → `writeCallback_()`。

### 3.5 `TcpConnection::handleRead` 到 `EchoServer::onMessage`

收到 `POLLIN` 后，`Channel` 调用 `TcpConnection::handleRead`。它调用 `inputBuffer_.readFd(channel_->fd(), &savedErrno)`：

- `n > 0`：调用 `messageCallback_(shared_from_this(), &inputBuffer_, receiveTime)`；在 `EchoServer::onMessage` 中读取缓冲并通过 `conn->send(&msg)` 回写。[Echo 回调](https://github.com/chenshuo/muduo/blob/v2.0.2/examples/simple/echo/echo.cc#L34)
- `n == 0`：说明对端发送了 FIN（EOF），调用 `handleClose()`；后者 `channel_->disableAll()` 撤掉内核关注，并通过 `closeCallback_` 通知 `TcpServer` 从连接表移除连接。[TcpConnection 读与 EOF](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L347)
- `n < 0`：转交 `handleError()` 记录错误码。

### 3.6 用上游源码与测试验证契约

在 Muduo `v2.0.2` 源码根目录可用以下检索快速核对实现与单测：

```text
rg -n "void (EventLoop::loop|EPollPoller::poll|Channel::handleEventWithGuard|TcpConnection::handleRead)" muduo/net
rg -n "tie\(|updateChannel|removeChannel" muduo/net/Channel.cc muduo/net/poller/EPollPoller.cc
```

上游仓库的 `muduo/net/tests/Channel_test.cc` 单独验证了 `Channel` 的事件回调分发、`timerfd` 绑定与生命期行为；`muduo/net/tests/EventLoop_unittest.cc` 验证了循环归属线程与唤醒分发。[Channel 测试](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/tests/Channel_test.cc) · [EventLoop 单测](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/tests/EventLoop_unittest.cc)

## 4. 可迁移的设计技巧

| 做法 | 收益 | 代价与适用边界 |
|---|---|---|
| 用 `epoll_event.data.ptr` 直接存 `Channel*` | 就绪分发无需再查哈希表，一次指针转换直达回调载体 | 必须在 `Channel` 析构前先 `EPOLL_CTL_DEL` 并从 `channels_` 抹除，避免悬空指针 |
| 用 `kNew / kAdded / kDeleted` 区分注册状态 | 暂停与恢复监听时能准确映射 `ADD` / `MOD` / `DEL`，不重复触发 `EEXIST` / `ENOENT` | 需要 `Channel` 和 `Poller` 严格在所属 loop 线程同步维护 `index_` |
| `tie_` 用 `weak_ptr` 守卫回调栈帧 | 回调里任意删除容器中的 `shared_ptr`，不会在 `handleEventWithGuard` 返回前销毁 `Channel` 自身 | 每次事件分发多一次原子引用计数加减；前提是业务对象必须用 `shared_ptr` 管理 |
| 区分 `POLLHUP && !POLLIN` 与 `POLLRDHUP` | 对端半关闭时优先把接收缓冲残余数据读干净再关闭 | 读回调必须按 `read() == 0` 作为真正的流结束信号 |
| 满 `events_` 容量时按倍扩容 | 活跃连接突增时避免单次 `epoll_wait` 截断长期积压 | 需结合单轮事件处理时长防止尾部饿死 |

## 5. 反例、故障排查与变更评审练习

### 5.1 常见反例

| 看起来省事的做法 | 实际后果 | 正确做法 |
|---|---|---|
| LT 模式下 `readCallback` 因业务忙直接 `return`，不读 socket 也不 `disableReading()` | 内核接收缓冲持续非空，每轮 `epoll_wait` 立刻返回，I/O 线程 100% 空转 | 要么把字节读进用户态缓冲并处理背压，要么调用 `disableReading()` 暂停关注 |
| 只把 `Channel` 从容器删掉或直接 `delete`，忘了先 `disableAll()` + `remove()` | 内核 `epoll` 仍保留该 `fd` 的 `data.ptr`，下次就绪直接解引用野指针崩溃 | 析构前必须 `disableAll()` 触发 `EPOLL_CTL_DEL`，再 `remove()` 擦除 `channels_` |
| 以为 `EPOLL_CTL_DEL`（`kDeleted`）后就彻底销毁了映射 | 仅从内核红黑树摘除，`channels_` 里仍保留记录 | 需要永久移除连接时必须走 `removeChannel()` 将状态复位为 `kNew` |

### 5.2 用现象决定第一个断点

| 线上现象 | 第一个排查点 | 期望看到的证据 |
|---|---|---|
| 空闲连接多，CPU 突然长期 100% 且 `iteration_` 狂飙 | `EPollPoller::poll` 与 `Channel::handleEventWithGuard` | `ready` 持续为 1，`revents` 固定是 `IN` 或 `OUT` 且读/写回调没消费也没撤回关注 |
| 客户端发了数据但 `onMessage` 再也不触发 | `Channel::events()` 与 `EPollPoller::updateChannel` | `index_` 停在 `kDeleted` (2) 或 `events_` 未含 `POLLIN`，没有重新 `enableReading()` |
| 客户端断连瞬间服务进程段错误 | `TcpConnection::connectEstablished` 的 `tie()` 与 `Channel::~Channel` | 是否漏调用 `tie(shared_from_this())`，或未在 `remove()` 前先 `disableAll()` |
| 大量连接同时发包时部分连接延迟抖动 | `EPollPoller::poll` 后的 `events_.size()` 与单轮耗时 | `numEvents == events_.size()` 连续触发扩容，或单个长 `onMessage` 阻塞同 loop 其他通道 |

### 5.3 变更评审练习

**评审提案**：一位同事提交 PR，想做两处“性能优化”：
1. 为了省去每次 `handleEvent()` 的 `weak_ptr::lock()` 原子开销，删掉 `Channel::tie_`；
2. 为了减少系统调用，把 `EPollPoller::update` 统一加上 `EPOLLET`（边缘触发），但保持 `TcpConnection::handleRead` 只调用一次 `readFd` 不改。

**请回答以下三个评审问题**：
1. 这两项改动各自破坏了哪条核心不变量？
   - 删掉 `tie_` 破坏了「回调函数运行期间，拥有 `Channel` 的 `TcpConnection` 至少存活到 `handleEventWithGuard()` 退出」的不变量；一旦对端 EOF 触发 `handleClose()` 从 `TcpServer` map 移除最后的外部强引用，后续 `eventHandling_ = false;` 会写入已释放内存。
   - 改 `EPOLLET` 但不循环读到 `EAGAIN` 破坏了「用户态已排空或仍能再次被唤醒」的不变量；当一次到达的数据大于单次 `readFd` 读取上限（或 64KB 栈缓冲与 `Buffer` 切分边界外仍有残余字节），后续再无新包到达时，残余数据将永远卡在内核缓冲里不再触发 `EPOLLIN`。
2. 在不改动业务逻辑的前提下，哪个场景能最快抓出问题？
   - 对端发送一段数据并立即 `close()`（或触发大包分段未读空）即可复现：`tie_` 缺失会在 EOF 自删测试中立刻触发 UAF/段错误；`EPOLLET` 不循环读会在未读空测试中让后续 `runOnce` 直接超时返回 `0`。
3. 最小回归测试应该保留哪些断言？
   - 保留 `Channel` 在 `handleEvent` 内擦除外部 `shared_ptr` 时 `weak_ptr.expired() == false`、析构严格发生在 `handleEvent()` 之后；以及接收缓冲未排空时下次仍可被唤醒或完整读取全部字节直到 `EAGAIN`。

## 6. C++20 Linux 实验与实测结果

### 6.1 模块拆分与职责

实验位于 `code/`（无 Boost 依赖，纯标准库 + Linux `epoll` / POSIX socket，单文件均不超过 400 行）：

| 文件 | 职责 |
|---|---|
| `code/channel.hpp` / `code/channel.cpp` | `Channel` 事件掩码、`kNew/kAdded/kDeleted` 状态、静态标志位断言与 `tie_` 守卫 |
| `code/epoll_poller.hpp` / `code/epoll_poller.cpp` | `epoll_create1/ctl/wait` 封装、状态机校验、`events_` 倍增扩容与统计计数 |
| `code/event_loop.hpp` / `code/event_loop.cpp` | 单轮 `runOnce()` 驱动：`poll` → 分发 `active_channels_` → 更新 `event_handling_` |
| `code/echo_scenarios.hpp` / `code/echo_scenarios.cpp` | 环回非阻塞 TCP 测试夹具，编排 3 个对照场景与断言 |
| `code/main.cpp` | 解析命令行参数并分发对应场景 |

### 6.2 在系统临时目录构建并运行

在 Linux 或 WSL2 的仓库根目录运行（测试结束后通过 `trap` 自动清理临时目录）：

```bash
(
    set -eu
    build=$(mktemp -d "${TMPDIR:-/tmp}/archdesign-day008-XXXXXX")
    trap 'rm -rf -- "$build"' EXIT
    cmake -S step2/week-02-muduo/day-008-reactor-echo/code -B "$build"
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
build=$(mktemp -d /tmp/archdesign-day008-XXXXXX)
cleanup() { rm -rf -- "$build"; }
trap cleanup EXIT
cmake -S /mnt/d/my_project/ArchDesign/step2/week-02-muduo/day-008-reactor-echo/code -B "$build"
cmake --build "$build" --parallel 2
cd "$build"
ctest --output-on-failure -V
"""
res = subprocess.run(['wsl', '-e', 'bash', '-s'], input=script.encode('utf-8'))
raise SystemExit(res.returncode)
'@ | python -
```

</details>

### 6.3 实测 A · 空闲连接 vs 活跃连接 (`idle_vs_active`)

| 阶段 | `epoll_wait` 返回 `ready` | 空闲连接 `handle_count` | 活跃连接状态变化 | 关键结论 |
|---|---:|---:|---|---|
| 两条连接均静默 (`30ms`) | 0 | 0 | `timeout_polls=1`，`channels=2` | 空闲连接不会触发任何用户回调 |
| 仅活跃连接发 `"hello-reactor\n"` | 1 | 0 | `revents=IN`，`reads=1`，回显 14 B | `epoll` 只把活跃 `Channel` 交给 `EventLoop` |
| 活跃连接关闭（EOF） | 1 | 0 | `active_eof=1`，`idx=-1` (`kNew`)，`channels=1` | 摘除失效连接只执行 `ctl_del=1`，空闲连接仍为 0 唤醒 |

### 6.4 实测 B · LT 模式下未读缓冲的重复唤醒 (`level_triggered_unread`)

| 阶段 | `runOnce` 次数 | 唤醒次数 `ready` | `Channel::index_` | `ctl_del / ctl_add` | 说明 |
|---|---:|---:|---:|---:|---|
| 收到 `"ping"` 但故意不 `read()` | 3 | 3 | `1` (`kAdded`) | `0 / 1` | LT 模式下未读空缓冲导致每次 `poll` 立即返回 |
| 调用 `disableReading()` | 1 | 0 | `2` (`kDeleted`) | `1 / 1` | 从 `epoll` 暂时摘除后循环立刻休眠，数据仍留在内核缓冲 |
| 再 `enableReading()` 并排空回显 | 1 + 1 | 1（排空后 0） | `1` (`kAdded`) | `1 / 2` | 重新注册后立刻读出完整 `"ping"` 并回显，之后不再误唤醒 |

### 6.5 实测 C · EOF 自毁与 `tie_` 生命期保护 (`tie_guard_and_eof`)

`data_ready=1 reply=bye eof_ready=1 expired_inside_close=0 expired_after_run_once=1 event_handling_inside_close=1 guarded_skip_count=1`

实际记录到的完整生命周期序列为：

```text
eof_in_read_cb -> erased_map_on_close -> session_destroyed -> after_run_once
```

1. 回调里 `sessions.erase("tied-conn")` 时，`expired_inside_close` 仍为 `0`（`false`），证明 `Channel::handleEvent()` 栈上的 `guard` 延长了 `Session` 生命期；
2. 直到 `handleEventWithGuard()` 结束、`guard` 离开作用域，才打印 `session_destroyed`，且此时 `~Channel()` 对 `!event_handling_` 与 `!added_to_loop_` 的断言全部成立；
3. 对绑定已失效 `weak_ptr` 的独立 `Channel` 派发 `EPOLLIN`，`guarded_skip_count=1` 且读回调未执行。

**验证范围**：2026-12-04 在本机 WSL2 Ubuntu 20.04（Linux 6.6.87 / GCC 9.4.0 / CMake 3.16.3）上以 `-Wall -Wextra` 无警告编译通过，CTest **3/3** 全部通过（耗时 0.09s），临时构建目录已自动清理。因实验直接调用 Linux `epoll` 与 POSIX socket，未在原生 Windows 运行。

## 7. 迁移到自己的网络服务

- **接口**：把事件对象（`Channel`）的所有权与 `Poller` 的非拥有映射严格分离；暴露显式的暂停/恢复关注接口（如背压时的 `disableReading`）。
- **测试**：必须包含三条必测用例——空闲连接零唤醒测试、LT 未消费缓冲时的行为或主动撤回关注测试、回调内部删除连接所有权时的生命期测试。
- **观测**：按 loop 统计 `poll_calls`、`timeout_polls`、`ready_events_total`、`ctl_add/mod/del` 次数与 `events_` 扩容次数；把“空转率”（`poll_calls` 极高但业务字节数为 0）接入告警。
- **变更**：在 LT 与 ET 之间切换，或修改 `Channel` 析构/移除顺序时，必须先用静态断言和单测覆盖半关闭（`POLLRDHUP`）与回调内自毁路径。

## 8. 练习

1. **基础**：在 `echo_scenarios.cpp` 的 `scenario_idle_vs_active` 中，给活跃连接分两次各发送 7 字节，观察 `active_reads` 与回显总字节数是否一致。
2. **进阶**：在 `Channel` 中去掉 `tie_` 守卫逻辑（保留 `sessions.erase`），在 WSL2 下重新编译运行 `tie_guard_and_eof`，观察 `Channel::~Channel` 的断言失败或内存错误发生在哪一行。
3. **挑战**：扩展 `echo_scenarios.cpp` 增加一次 `POLLRDHUP` 对端半关闭（客户端 `shutdown(fd, SHUT_WR)` 但仍保持读端接收回显），验证在 `POLLIN` 同时就绪时是否能先把残余数据回显再关闭连接。

## 9. 自测题

<details>
<summary>点击展开答案</summary>

1. **为什么 `EPollPoller` 需要区分 `kDeleted` (2) 和从 `channels_` 彻底删除 (`kNew`, -1)？**
   **答案**：`kDeleted` 表示 `fd` 暂时不关注任何事件（已通过 `EPOLL_CTL_DEL` 移出内核红黑树），但 `Channel*` 仍在 `channels_` 映射表里，下次 `enableReading()` 可直接用 `EPOLL_CTL_ADD` 恢复；只有连接销毁调用 `removeChannel()` 时才从 `channels_` 抹除并重置为 `kNew`。
2. **为什么 `(revents_ & POLLHUP) && !(revents_ & POLLIN)` 才在 `Channel` 里直接触发 `closeCallback_`？**
   **答案**：内核接收缓冲里可能还有尚未读走的最后几字节，若此时有 `POLLIN`，应优先走 `readCallback_` 把数据读空，等读到 `0`（EOF）再关闭，避免丢数据。
3. **`Channel::tie_` 用 `weak_ptr` 而不是 `shared_ptr` 绑定 `TcpConnection` 的原因是什么？**
   **答案**：`TcpConnection` 自己持有 `unique_ptr<Channel>`。如果 `Channel` 再反向持有 `shared_ptr<TcpConnection>`，会形成强引用环导致连接永远无法释放。用 `weak_ptr` 仅在真正进入 `handleEvent()` 时临时升级为栈上局部 `shared_ptr`。

</details>

## 10. 模式卡片

| 模式 | 解决什么问题 | 代价与限制 | 不适用场景 |
|---|---|---|---|
| 三态索引 (`kNew/kAdded/kDeleted`) | 统一管理 `epoll_ctl` 的 `ADD/MOD/DEL`，支持安全暂停与恢复监听 | `Channel` 与 `Poller` 必须在同一 loop 线程同步更新状态 | 无状态一次性 `poll` 调用（不需要增量修改关注集） |
| `weak_ptr` `tie_` 守卫 | 防止事件回调内部释放连接所有权时提前析构 `Channel` 引发 UAF | 每次回调多一次原子引用计数操作；要求连接由 `shared_ptr` 托管 | 栈对象或确定绝不在回调中销毁自身的静态通道 |
| LT 消费/撤回约束 | 保证就绪数据不丢失且循环不失控空转 | 需要写缓冲排空后及时 `disableWriting()`，暂停读时调用 `disableReading()` | 需要极高连接数且严格自管状态沿的纯 ET 定制引擎 |

## 11. 下次预习

- **阅读**：Day 09 · 从 `accept` 到 `one loop per thread`（[Week 02 导读](../00-primer.md#按七个问题读源码) · [Acceptor](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/Acceptor.cc#L55) · [TcpServer::newConnection](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpServer.cc#L71)）。
- **带着问题**：配置 2 个 I/O 线程时，`accept()`、新连接的 `Channel` 注册以及后续 `onMessage` 回调分别在哪个线程执行？如果新连接恰好被分配到另一个线程的 `EventLoop`，`connectEstablished` 是怎样安全切过去注册到那个线程的 `epoll` 上的？
