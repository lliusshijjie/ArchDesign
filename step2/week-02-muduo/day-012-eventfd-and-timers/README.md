---
day: "12"
week: 2
delivered_on: "2026-12-08"
title: "跨线程投递、eventfd 与定时器"
tool: "Muduo v2.0.2"
source:
  - "muduo/net/EventLoop.cc: EventLoop::loop, runInLoop, queueInLoop, wakeup, handleRead, doPendingFunctors"
  - "muduo/net/TimerQueue.cc: TimerQueue::addTimer, cancel, handleRead, getExpired, reset, resetTimerfd"
  - "muduo/net/EventLoop.h: wakeupFd_, pendingFunctors_, callingPendingFunctors_"
  - "muduo/net/TimerQueue.h: TimerList, ActiveTimerSet, cancelingTimers_"
patterns:
  - "非拥有线程任务归口到目标 EventLoop 执行"
  - "eventfd 唤醒阻塞中的 epoll_wait"
  - "swap 局部队列缩小临界区防重入死锁"
  - "timerfd 把定时到期统一为可读 fd 事件"
  - "cancelingTimers 延后清理自取消定时器"
prerequisites:
  - "Day 08 从 TCP 回显追 Reactor"
  - "Day 11 非阻塞发送、写缓冲与背压"
estimated_minutes: 105
primary_language: "C++20"
environment: "Linux / WSL2"
---

# Day 12 · 跨线程投递、eventfd 与定时器

> `EventLoop` 用 `eventfd` 让跨线程任务和“回调期新增任务”在零超时等待下唤醒 `epoll_wait`，并用局部 `swap` 把持锁时间压到只有一次指针交换；`TimerQueue` 用 `timerfd` 把时间推进变成同一条 `epoll` 路径上的可读事件，任何阻塞该线程的回调都会直接推迟挂在其上的定时器与排队任务。

## 0. 工程问题与运行前预测

一个多线程服务由业务工作线程调用 `conn->send()`，并在每条连接上挂了 `30ms` 的超时检查定时器。上线后遇到两个看似无关、实则共用同一条 `EventLoop` 链路的故障：

1. 某条连接闲置时，跨线程投递或 `doPendingFunctors()` 期间排入的收尾任务没有立即执行，而是整整等满一次 `epoll_wait` 的 `5000ms`（Muduo 默认 `10000ms`）超时才跑。
2. 当一个回调里意外执行了 `120ms` 的同步阻塞操作时，不仅本该在 `30ms` 和 `60ms` 触发的两个定时器同时迟到，连阻塞中途跨线程投递进来的紧急取消任务也一起被卡住。

沿着跨线程投递与定时唤醒追踪今天要回答的四个问题：

1. 调用 `runInLoop(cb)` 时，当前线程是不是 `EventLoop` 所属线程会造成什么执行差异？
2. 明明已经在 `EventLoop` 线程内部执行 `doPendingFunctors()` 了，为什么此时再调 `queueInLoop()` 仍然必须写 `wakeupFd_`？
3. `doPendingFunctors()` 为什么不直接加锁遍历 `pendingFunctors_`，而要先 `swap` 到局部变量再解锁执行？
4. 如果周期定时器在自己的回调函数里调用 `cancel(self)`，为什么不能直接当场从待归档列表里忽略或删掉，而需要 `callingExpiredTimers_` 和 `cancelingTimers_`？

### 运行前预测

| 场景 | 操作或注入 | 你的预测 |
|---|---|---|
| A · 睡眠中的唤醒 | `epoll_wait` 超时设为 `5000ms`，主线程向空闲 I/O 线程依次 `runInLoop` 三个任务 | 任务延迟接近 `0ms` 还是 `5000ms`？执行顺序如何？ |
| B · 嵌套投递顺序 | 在 `doPendingFunctors()` 回调里先 `queueInLoop(Q)`，再 `runInLoop(I)`，最后写 `"outer-end"` | `Q`、`I`、`"outer-end"` 谁先执行？`Q` 会等满 `5000ms` 吗？ |
| C · 阻塞 120ms | 挂上 `+30ms`、`+60ms` 定时器后阻塞 I/O 线程 `120ms`，第 `20ms` 时主线程再 `queueInLoop(P)` | 定时器和 `P` 谁先跑？`+30ms` 定时器大约延迟多少毫秒？ |
| D · 自取消与同刻 | 周期定时器第 3 次触发时在回调内 `cancel(self)`；另有两个相同到期时刻的定时器 | 周期定时器会多跑第 4 次吗？同刻到期会丢失其中一个吗？ |

## 1. 设计背景与约束

### 1.1 为什么用 `runInLoop` / `queueInLoop` 替代业务连接锁

Muduo 坚持 **One Loop Per Thread**：每个 `TcpConnection` 的 `Channel`、`outputBuffer_` 和状态机只允许在其所属 `EventLoop` 线程读写。如果允许外部工作线程直接改写 `Channel::events_` 或 `outputBuffer_`，就得在 `send`、`handleWrite`、`handleClose` 到处加锁，极易和用户的回调互相死锁。

因此 Muduo 把跨线程协作收敛成一个单向队列：

- 本线程调用 `runInLoop(cb)`：零锁、零入队、当场同步执行；
- 跨线程调用 `runInLoop(cb)`：转入 `queueInLoop(cb)`，加锁放进 `pendingFunctors_` 并写入 `wakeupFd_` 唤醒目标线程。

### 1.2 为什么选择 `eventfd` 与 `timerfd` 统一进 `epoll`

传统实现常常用 `pipe` 做线程唤醒、用 `SIGALRM` 或独立定时器线程管理超时，结果会引入额外的 fd 配对、信号可重入限制或跨线程竞态。Linux 内核提供的两个抽象把它们全部统一进同一个 `epoll_wait`：

| 内核机制 | 创建与读取 | 如何接入 Reactor | 相比旧方案的收益 |
|---|---|---|---|
| `eventfd` | `::eventfd(0, EFD_NONBLOCK \| EFD_CLOEXEC)`；读/写都是 8 字节 `uint64_t` | 只占用 **1 个 fd**（`pipe` 需要 2 个）；内核自动累加计数器 | 不占两倍 fd 名额，写端不阻塞，单次 8B `read` 即可清零多次合并唤醒 |
| `timerfd` | `::timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK \| TFD_CLOEXEC)` | 用 `timerfd_settime` 设定最近一次到期时间，到期时变为 `POLLIN` 可读 | 与网络 socket 共享同一条单线程事件循环，定时器回调天然无需锁 |

代价同样明确：**Reactor 线程上只有一条主路**——`epoll_wait` 返回的 socket/timerfd 事件与 `doPendingFunctors()` 顺序执行，任何一个回调阻塞，同一线程里的网络读写、跨线程投递和定时器触发都会一起顺延。

## 2. 架构、数据流与状态

```mermaid
flowchart TD
    C["任意线程调用 runInLoop(cb)"] --> T{"isInLoopThread()?"}
    T -->|是| IN["同步直接执行 cb()"]
    T -->|否| Q["queueInLoop(cb): 加锁追加到 pendingFunctors_"]
    Q --> W{"!isInLoopThread() || callingPendingFunctors_?"}
    W -->|是| EFD["write(wakeupFd_, 1) 唤醒 eventfd"]
    W -->|否| WAIT["无需额外唤醒"]
    EFD --> EP["I/O 线程 epoll_wait 立刻返回"]
    TFD["timerfd 到期可读 (POLLIN)"] --> EP
    EP --> CH["Channel::handleEvent() 依次处理活跃 fd"]
    CH -->|timerfd| TQ["TimerQueue::handleRead() -> getExpired -> 回调 -> reset"]
    CH -->|wakeupFd| WK["handleRead() 排空 8 字节计数"]
    CH --> DP["doPendingFunctors(): 持锁 swap 局部 vector 后解锁执行"]
```

### 2.1 一轮事件循环的时序边界

```mermaid
sequenceDiagram
    participant M as 外部线程 / Main
    participant K as Kernel (epoll / eventfd / timerfd)
    participant L as EventLoop (I/O 线程)
    participant TQ as TimerQueue
    Note over L,K: L 正阻塞在 epoll_wait(timeout=5000ms)
    M->>L: runInLoop(cb) -> queueInLoop(cb)
    M->>K: write(wakeupFd_, 1)
    K-->>L: epoll_wait 立刻返回 [wakeupFd_: POLLIN]
    L->>K: read(wakeupFd_, 8B) 清空计数
    L->>L: doPendingFunctors() (callingPendingFunctors_ = true)
    Note over L: 若 cb 内部再调 queueInLoop(next):
    L->>K: 因 callingPendingFunctors_ 为真，再写 wakeupFd_
    Note over L: cb 睡眠 120ms，期间 timerfd(+30ms/+60ms) 到期
    L->>L: doPendingFunctors() 结束 -> 回到下一轮 epoll_wait
    K-->>L: 立刻返回 [timerfd_: POLLIN, wakeupFd_: POLLIN]
    L->>TQ: timer_channel_ 先处理完所有到期定时器
    L->>L: 本轮 activeChannels_ 结束后再执行 doPendingFunctors(next)
```

### 2.2 关键状态与所有权

| 状态 / 字段 | 所属对象 | 线程与锁约束 | 维护的不变量 |
|---|---|---|---|
| `wakeupFd_` & `wakeupChannel_` | `EventLoop` | 只在所属线程读；任意线程写 | `wakeupChannel_` 常驻监听 `POLLIN`，析构前 `disableAll()` + `remove()` |
| `pendingFunctors_` | `EventLoop` | 每次读写受 `mutex_` 保护 | `doPendingFunctors()` 只持锁做 `swap`，执行回调时绝不持锁 |
| `callingPendingFunctors_` | `EventLoop` | 仅所属线程修改（原子/受保护读） | 为真时，本线程调 `queueInLoop` 仍必须写 `wakeupFd_` |
| `timers_` (`std::set<Entry>`) | `TimerQueue` | 仅所属线程访问（无锁） | 以 `(Timestamp, Timer*)` 或 `(TimePoint, seq)` 为键，允许同刻多个定时器并存 |
| `callingExpiredTimers_` & `cancelingTimers_` | `TimerQueue` | 仅所属线程访问 | 回调期间收到自取消请求时暂存进 `cancelingTimers_`，防止周期定时器被 `reset()` 重新激活 |

## 3. Muduo `v2.0.2` 源码关键路径

固定追踪 **Muduo `v2.0.2`** 的 [EventLoop.cc](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/EventLoop.cc) 与 [TimerQueue.cc](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TimerQueue.cc)。

### 3.1 `EventLoop::runInLoop` 与 `queueInLoop`

[`EventLoop::queueInLoop`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/EventLoop.cc#L148) 周边分成两条路：

1. `runInLoop(cb)` 检查 `isInLoopThread()`：若是本线程，同步调用 `cb()`；否则转交 `queueInLoop(cb)`。
2. `queueInLoop(cb)` 加锁把任务 `push_back` 进 `pendingFunctors_`，离开临界区后检查：
   ```cpp
   if (!isInLoopThread() || callingPendingFunctors_)
   {
     wakeup();
   }
   ```
   **为什么第二项 `callingPendingFunctors_` 不可省略？** 当 `doPendingFunctors()` 正在执行某条回调（`callingPendingFunctors_ == true`），这条回调自己（或它触发的 `writeCompleteCallback_`、`closeCallback_`）调用了 `queueInLoop()`。虽然当前就在 I/O 线程，但本轮 `doPendingFunctors()` 已经 `swap` 过队列、即将回到下一轮 `epoll_wait` 阻塞睡眠！若不写一次 `wakeupFd_`，新任务只能干等下一次其他 socket 就绪或 `epoll_wait` 超时（最长 10 秒）。

### 3.2 `EventLoop::doPendingFunctors`：局部 `swap` 防死锁与缩小锁粒度

在 [`EventLoop::loop`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/EventLoop.cc#L103) 的每轮末尾进入 `doPendingFunctors()`：

1. 置 `callingPendingFunctors_ = true`；
2. 持 `mutex_` 将 `pendingFunctors_` 与栈上空的局部 `std::vector<Functor> functors` 交换，立刻解锁；
3. 依次执行 `functors` 里的所有任务；
4. 置 `callingPendingFunctors_ = false`。

这样做同时保住两条底线：**不死锁**（若回调里又调 `queueInLoop()`，不会在同一把 `mutex_` 上二次加锁）且**不阻塞其他生产者线程**（外部工作线程在任务执行期间仍可随时往 `pendingFunctors_` 入队）。

### 3.3 `TimerQueue::handleRead`、`resetTimerfd` 与防自取消

[`TimerQueue::handleRead`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TimerQueue.cc#L116) 处理 `timerfd` 的可读事件：

1. **排空 `timerfd`**：`readTimerfd()` 读走 8 字节到期计数，否则 LT 模式下 `epoll` 会持续空转。
2. **`getExpired(now)` 批量摘除**：使用 `(now, UINTPTR_MAX)` 作为哨兵做 `lower_bound`，一次取出所有 `expiration <= now` 的定时器——由于键是 `(Timestamp, Timer*)` 二元组，即使多个定时器拥有**完全相同的到期时间**，指针地址不同也不会互相覆盖或丢失。
3. **回调期保护**：置 `callingExpiredTimers_ = true` 并清空 `cancelingTimers_`，逐个执行 `expired` 列表中的回调，再置 `callingExpiredTimers_ = false`。
4. **`reset(expired, now)`**：检查刚到期的定时器——只有 `repeat() && cancelingTimers_.find(...) == end()` 的周期定时器才会被重新计算 `expiration` 并插回 `timers_`；其余（包括一次性定时器与在回调内被自取消的周期定时器）直接销毁释放。最后若 `timers_` 非空，调 `resetTimerfd()` 用新的队头重置内核 `timerfd`。
5. **`< 100us` 保护**：`howMuchTimeFromNow()` 把不足 `100` 微秒的差值钳位到 `100us`，因为传给 `::timerfd_settime()` 的 `itimerspec` 若全为 `0`，在 Linux 上的语义是**撤防（disarm）定时器**而非“立即触发”。

### 3.4 上游 `rg` 与测试入口

在 Muduo `v2.0.2` 源码根目录可用以下命令对照实现与单测：

```text
rg -n "void EventLoop::(loop|runInLoop|queueInLoop|doPendingFunctors|wakeup|handleRead)" muduo/net/EventLoop.cc
rg -n "void TimerQueue::(addTimerInLoop|cancelInLoop|handleRead|reset)" muduo/net/TimerQueue.cc
rg -n "howMuchTimeFromNow|cancelingTimers_" muduo/net/TimerQueue.cc
```

上游测试入口：[`EventLoop_unittest.cc`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/tests/EventLoop_unittest.cc)（验证 `runInLoop`/`queueInLoop` 跨线程调度）与 [`TimerQueue_unittest.cc`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/tests/TimerQueue_unittest.cc)（验证单次、周期、重复取消及自取消语义）。

## 4. 可迁移的设计技巧

| 做法 | 收益 | 代价与适用边界 |
|---|---|---|
| 用 `swap` 把队列内容换到栈上局部变量再执行 | 持锁时间降为 $O(1)$，彻底消除回调内重入 `queueInLoop` 的死锁风险 | 局部 `vector` 释放前队列里的对象会持续存活到本批全部执行完 |
| 用 `callingPendingFunctors_` 补齐同线程延迟任务的唤醒 | 避免延后清理/尾活任务等满整轮 `epoll_wait` 超时才运行 | 会产生一次额外的 `eventfd` 写与下一轮立即唤醒 |
| 用 `(Timestamp, unique_id/ptr)` 作为有序集合键 | 同毫秒/同纳秒到期的多个定时器天然保序不冲突 | 查找取消需要按唯一标识或配合哈希表索引 |
| 用 `callingExpiredTimers_` + `cancelingTimers_` 处理回调期取消 | 避免在回调期间直接销毁正在遍历的定时器或误重装已取消的周期定时器 | 取消状态跨“本次执行”到“reset 重装”两个阶段，需确保每轮清空 `cancelingTimers_` |
| 相对超时最小钳位（`>= 100us`）后再调用 `timerfd_settime` | 防止因系统调度抖动算成 `0` 而把内核定时器意外撤防 | 到期已过的定时器会延后至多约 `100us` 触发 |

## 5. 反例、故障排查与变更评审练习

### 5.1 常见反例

| 看起来能简化代码的做法 | 实际后果 | 正确做法 |
|---|---|---|
| `doPendingFunctors()` 直接持 `mutex_` 遍历并执行回调 | 只要回调里再调 `queueInLoop()` 就当场自锁卡死；外部线程也全被挡在锁外 | 持锁仅 `swap` 到局部 `vector`，立刻释放锁后再执行 |
| 把 `queueInLoop()` 的条件写成 `if (!isInLoopThread()) wakeup();` | `doPendingFunctors()` 内（如 `writeComplete` / 延迟清理）排入的新任务会被晾到下一轮超时（5~10 秒） | 保留 `!isInLoopThread() || callingPendingFunctors_` |
| 计算 `when - now` 小于等于 `0` 时把 `0` 原样传给 `timerfd_settime` | 内核将全 `0` 解释为停止定时器，该定时器再也不会触发 | 小于 `100us` 时钳位到 `100us`（或直接立即就地触发/投递） |
| 在 `EventLoop` 回调里做同步磁盘读、慢 RPC 或 `sleep` | 阻塞同一线程上的所有 I/O、跨线程队列和全部定时器 | 耗时或阻塞工作抛给业务线程池，算完再 `runInLoop` 回来 |

### 5.2 用现象决定第一个断点

| 线上现象 | 第一个排查点 | 期望看到的证据 |
|---|---|---|
| 跨线程投递在无连接收发时延迟固定等于 poll 超时（如 `5000ms` / `10000ms`） | `EventLoop::queueInLoop` 的 `wakeup()` 条件与 `wakeupChannel_` 注册状态 | 是否漏掉 `callingPendingFunctors_` 判断，或忘了对 `wakeupChannel_` 调 `enableReading()` |
| 定时器准时性忽好忽坏，伴随大量周期性长延迟尖峰 | 同一 `EventLoop` 上所有 I/O 与定时回调的单次耗时 | 是否有某个回调或任务占用线程超过定时周期，导致 `handleRead` 被延后调度 |
| 周期定时器回调里调用了 `cancel`，下个周期却依然复活触发 | `TimerQueue::cancelInLoop` 与 `reset()` 对 `cancelingTimers_` 的检查 | `callingExpiredTimers_` 是否正确置位，`reset()` 是否过滤了 `cancelingTimers_` |
| CPU 在毫无定时器任务时依然每秒疯狂唤醒 | `TimerQueue::handleRead` 里的 `::read(timerfd_)` | 是否在 LT 模式下忘了读走 8 字节计数，导致 `timerfd` 持续可读 |

### 5.3 变更评审练习

**评审提案**：一位同事提交 PR，想优化 `EventLoop` 的“热路径开销”：
1. 在 `doPendingFunctors()` 里删掉局部 `vector` 和 `swap`，直接持 `std::lock_guard` 遍历 `pendingFunctors_` 并逐个执行，执行完 `clear()`；
2. 把 `queueInLoop()` 里的 `if (!isInLoopThread() || callingPendingFunctors_)` 改成 `if (!isInLoopThread())`，理由是“本线程自己已经在跑了，不需要写 `eventfd` 自己叫醒自己”。

**请回答**：
1. **两条改动各自会造成什么故障？**
   - 改动 1 在回调内部再次调用 `queueInLoop()` 时会立刻在同一非递归 `std::mutex` 上**死锁**；即便回调没重入，长回调执行期间也会锁死所有外部工作线程的 `send()` / `runInLoop()`。
   - 改动 2 会破坏“在 `doPendingFunctors()` 内部调用 `queueInLoop()` 的任务能在当前循环立即可见”的约束：由于 `swap` 已发生、当前 `doPendingFunctors()` 不会重新扫描新增任务，该线程随后进入 `epoll_wait(poll_timeout_ms)` 睡眠，导致该任务白白滞留整整一个 `poll_timeout_ms`（如 5000ms）。
2. **用哪个最小回归测试能同时捕获这两个退化？**
   - 直接复用本课的 `same_vs_cross_thread`：在外层 `doPendingFunctors()` 回调里调用 `loop->queueInLoop(...)` 并断言总耗时 `< 500ms`（在 `poll_timeout_ms = 5000ms` 下）。改动 1 会当场死锁挂住超时，改动 2 会让 `nested_ms` 跳到 ~5000ms 触发断言失败。

## 6. C++20 Linux 实验与实测结果

### 6.1 模块拆分与职责

实验位于 `code/`，直接复用 Day 08 的 `channel.cpp`、`epoll_poller.cpp` 与 `event_loop.cpp`（不修改 Day 08 与 Day 11 代码，无 Boost 依赖），单文件不超过 335 行：

| 文件 | 职责 |
|---|---|
| `code/async_loop.hpp` / `code/async_loop.cpp` | 在 `EventLoop` 之上接入 `eventfd`、`runInLoop` / `queueInLoop`、`swap` 局部派发与 `callingPendingFunctors_` |
| `code/timer_queue.hpp` / `code/timer_queue.cpp` | 封装 `timerfd_create`/`timerfd_settime`、`(TimePoint, seq)` 集合、批量到期与自取消保护 |
| `code/timer_scenarios.hpp` / `code/timer_scenarios.cpp` | `LoopThread` 线程夹具，运行 3 组对照实验并断言顺序、耗时与计数 |
| `code/main.cpp` | 解析参数并调度对应场景 |

### 6.2 在系统临时目录构建并运行

在 Linux 或 WSL2 的仓库根目录运行（测试结束后通过 `trap` 自动清理临时目录）：

```bash
(
    set -eu
    build=$(mktemp -d "${TMPDIR:-/tmp}/archdesign-day012-XXXXXX")
    trap 'rm -rf -- "$build"' EXIT
    cmake -S step2/week-02-muduo/day-012-eventfd-and-timers/code -B "$build"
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
build=$(mktemp -d /tmp/archdesign-day012-XXXXXX)
cleanup() { rm -rf -- "$build"; }
trap cleanup EXIT
cmake -S /mnt/d/my_project/ArchDesign/step2/week-02-muduo/day-012-eventfd-and-timers/code -B "$build"
cmake --build "$build" --parallel 2
cd "$build"
ctest --output-on-failure -V
"""
res = subprocess.run(['wsl', '-e', 'bash', '-s'], input=script.encode('utf-8'))
raise SystemExit(res.returncode)
'@ | python -
```

</details>

### 6.3 实测 A · 同线程 vs 跨线程投递与嵌套唤醒 (`same_vs_cross_thread`)

| 测试项 | 实测执行顺序 | 耗时 | 关键计数 | 结论 |
|---|---|---:|---|---|
| 跨线程连续 3 个 `runInLoop` (`poll_timeout = 5000ms`) | `cross-1 -> cross-2 -> cross-3` | `0ms` | `delegated=4`, `wakeup_writes=5`, `wakeup_reads=3` | `eventfd` 立刻唤醒阻塞中的 `epoll_wait`，多次写入合并成 3 次 `read` |
| `doPendingFunctors()` 内先 `queueInLoop` 再 `runInLoop` | `outer-start -> same-thread-inline -> outer-end -> queued-next-iter` | `0ms` | `inline=1` | 同线程 `runInLoop` 立即内联执行；`callingPendingFunctors_` 触发 `wakeup()` 让 `queueInLoop` 下一轮立刻跑完，没等 `5000ms` |

### 6.4 实测 B · 阻塞回调对定时器与排队任务的影响 (`blocking_callback_timer_delay`)

| 阶段 | 基线延迟 (`+25ms`) | 被阻塞时的 `+30ms` 定时器延迟 | 被阻塞时的 `+60ms` 定时器延迟 | `timerfd_reads / resets` | 事件触发顺序 |
|---|---:|---:|---:|---:|---|
| 正常 vs `120ms` 阻塞回调 | `0ms` | **`90ms`** | **`60ms`** | `2 / 2` | `block-start -> block-end -> timer-early -> timer-mid -> post-while-blocked` |

- 阻塞回调持续 `120ms`，把本该在 `30ms` 与 `60ms` 触发的两个定时器分别推迟了 `90ms` 和 `60ms`；
- 阻塞结束进入下一轮 `epoll_wait` 时，先由 `timer_channel_` 批量处理已到期定时器，随后在循环尾部的 `doPendingFunctors()` 再执行阻塞期间投递的 `post-while-blocked`。

### 6.5 实测 C · 周期自取消、跨线程取消与同刻到期 (`timer_repeat_and_self_cancel`)

`rep_hits=3 self_cancels=1 canceled_fired=0 same_ts_fired=2 active_at_end=0 expired_callbacks=5 timerfd_reads=4`

1. 周期为 `20ms` 的定时器在第 3 次触发时于回调内调用 `cancel(rep_id)`，之后再等 `80ms` 未再触发（`rep_hits=3`, `self_cancels=1`）；
2. `+80ms` 到期的定时器在 `10ms` 时从主线程取消，`110ms` 后确认未触发（`canceled_fired=0`）；
3. 两个共享同一到期时间戳（`+25ms`）的定时器全部正常触发（`same_ts_fired=2`），结束时 `active_at_end=0` 无泄露。

**验证范围**：2026-12-08 在本机 WSL2 Ubuntu 20.04（Linux 6.6.87 / GCC 9.4.0 / CMake 3.16.3）上以 `-Wall -Wextra` 无警告编译通过，CTest **3/3** 全部通过（耗时 0.46s），临时构建目录已自动清理。因实验直接调用 Linux `epoll`、`eventfd` 与 `timerfd`，未在原生 Windows 运行。

## 7. 迁移到自己的网络服务

```text
[ ] 跨线程操作连接或状态时，是否全部收敛到 runInLoop / queueInLoop 而不是四处加业务锁？
[ ] pending 任务派发是否采用“持锁 swap 到局部队列 + 解锁后执行”？
[ ] 回调期间新增异步任务时，是否仍会唤醒 eventfd 以免卡到下次 poll 超时？
[ ] timerfd 设定的超时是否防了 0 值撤防，并处理了同刻多定时器与自取消？
[ ] 是否监控了事件循环单轮最大耗时（loop stall）与定时器实际触发延迟（timer lag）？
```

## 8. 练习

1. **基础**：在 `scenario_wakeup_order` 中把 `AsyncLoop` 构造参数设为 `5000ms`，临时注释掉 `async_loop.cpp` 里的 `|| calling_pending_functors_.load()`，重跑测试观察 `nested_ms` 的变化。
2. **进阶**：把 `timer_queue.cpp` 里 `resetTimerfd` 对 `< 100us` 的钳位临时去掉，并用 `when = Clock::now()` 投递一个立即可期定时器，观察 `timerfd_settime` 传入 `0` 后定时器是否还能触发。
3. **挑战**：给 `AsyncLoop` 补充每轮循环耗时直方图（统计 `runOnce` 与 `doPendingFunctors` 耗时），结合 Day 11 的写背压，设计一个“单连接发送空闲超时断连”的小机制（提示：记录最近写时间戳，挂 `100ms` 周期定时器检查）。

## 9. 自测题

<details>
<summary>点击展开答案</summary>

1. **为什么 `EventLoop` 选择 `eventfd` 而不是 `pipe` 做线程唤醒？**
   **答案**：`eventfd` 只消耗 1 个文件描述符（`pipe` 要消耗读写 2 个），且内核自带 64 位计数累加器，连续多次跨线程写不会塞满内核管道缓冲，读一次 8 字节就能全部消费。
2. **为什么 `TimerQueue` 只需要在添加“比当前最早到期还早”的定时器时才调用 `timerfd_settime`？**
   **答案**：内核只需在最近一次到期的时刻唤醒用户态；之后到期的定时器可以在那次 `handleRead()` 结束的 `reset()` 里再把下一个最近时刻设进 `timerfd`，大幅减少系统调用次数。
3. **为什么不直接把业务逻辑放进 `doPendingFunctors()` 的锁内执行？**
   **答案**：一来严重阻塞其他工作线程投递任务，二来只要任务内部（或调用的子函数）再调一次 `queueInLoop()`，立刻就会在同一把非递归互斥锁上死锁。

</details>

## 10. 模式卡片

| 模式 | 解决什么问题 | 代价与限制 | 不适用场景 |
|---|---|---|---|
| `eventfd` + `swap` 任务队列 | 跨线程安全投递到目标 I/O 线程，无回调期死锁 | 同线程延后任务多一次 `eventfd` 唤醒；阻塞回调会拖慢整条队列 | 跨进程通信或需要任务优先级抢占的调度器 |
| `timerfd` + 有序集合 | 把定时触发统一进单线程 `epoll` 循环，无定时器锁竞争 | 精度和准时性受同一 loop 中其他回调最长耗时约束 | 需要硬实时微秒级保障或回调可能长期阻塞的场景 |
| `cancelingTimers_` 延迟隔离 | 安全支持定时器在自身回调内取消自己 | 需在每次批量到期结束后显式过滤重装并清空集合 | 不支持周期任务或单线程外部句柄不可重入的场景 |

## 11. 下次预习

- **阅读**：Day 13 · 半关闭与连接生命周期（[Week 02 导读](../00-primer.md#按七个问题读源码) · [关闭写端 `TcpConnection.cc#L205`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L205) · [EOF 分支 `TcpConnection.cc#L347`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L347) · [连接清理 `TcpServer.cc#L100`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpServer.cc#L100)）。
- **带着问题**：如果连接上还有未发完的 `outputBuffer_` 此时调用 `shutdown()`，为什么不能立刻 `::shutdown(fd, SHUT_WR)`？为什么清理连接末尾 `TcpServer::removeConnectionInLoop` 一定要通过 `ioLoop->queueInLoop(connectDestroyed)` 把最后一步留到 `doPendingFunctors()` 里做？
