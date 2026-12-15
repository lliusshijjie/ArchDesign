---
day: "14"
week: 2
theme: "有界的多线程 TCP 回显服务"
days_covered: [8, 9, 10, 11, 12, 13]
delivered_on: "2026-12-10"
tool: "Muduo v2.0.2"
source:
  - "muduo/net/Acceptor.cc: Acceptor::handleRead"
  - "muduo/net/TcpServer.cc: TcpServer::newConnection, removeConnectionInLoop"
  - "muduo/net/EventLoop.cc: EventLoop::loop, queueInLoop, doPendingFunctors"
  - "muduo/net/poller/EPollPoller.cc: EPollPoller::poll, updateChannel"
  - "muduo/net/Channel.cc: Channel::handleEvent, tie_"
  - "muduo/net/Buffer.cc: Buffer::readFd"
  - "muduo/net/TcpConnection.cc: connectEstablished, handleRead, sendInLoop, handleWrite, handleClose, connectDestroyed"
  - "examples/asio/chat/codec.h: LengthHeaderCodec::onMessage"
estimated_minutes: 120
primary_language: "C++20"
environment: "Linux / WSL2"
---

# Week 02 复盘 · 有界的多线程 TCP 回显服务

> 本周不是单点阅读六个类，而是把 Reactor 分发、主从线程归属、字节流分帧、写缓冲背压、`eventfd` 投递与两段生命周期清理放进同一台多线程回显服务里，验证“正常分帧回显、慢连接有界驱逐、写未排空突然断连彻底清理”能同时成立。

## 0. 现场故障与运行前预测

一个上线运行的多线程长连接回显网关使用“4 字节大端长度 + 负载”协议。某晚值班同时收到三条告警：

1. 部分消息被拆包/粘包发送，业务侧偶尔收到残缺或粘在一起的帧；
2. 某几个移动客户端进入弱网停读后，服务端进程 RSS 迅速飙升，甚至怀疑会连带拖慢同一进程里的其他客户端；
3. 客户端在服务端还有十几万字节未写空时突然强制断连（`RST`），运维担心连接对象、epoll 句柄或写缓冲残留泄漏。

在运行第 3 节的组合实验之前，先用前六天的机制回答三个预测问题：

| 现象 | 涉及机制组合 | 你的预测 |
|---|---|---|
| A · 拆包 + 粘包并发 | 2 个 I/O 线程，连接 #1 先发 `2+2` 字节头+半包，再发 `2 帧 + 半帧` | #1 与 #2 会落到哪个 I/O 线程？半帧没到齐时字节留在哪里？ |
| B · 慢客户端爆写缓冲 | 连接 #1 停读同时狂发 `12 × 32 KiB`，连接 #2 正常收发（高水位 `64 KiB`、硬上限 `256 KiB`） | #1 被强踢时峰值写缓冲被压在多少？#2 的回显延迟会受影响吗？ |
| C · 排空途中断连 | 连接 #1 写缓冲积压 `> 64 KiB` 时客户端直接 `RST` | `pending_at_close` 是否大于 0？连接是否从 `connections_`、`EpollPoller`、堆内存中全部清零？后续新连接还能正常工作吗？ |

## 1. 一张图：从 `accept` 到分帧回显与断连清理的完整路径

```mermaid
flowchart TD
    AC["base loop: Acceptor::handleRead -> accept4"] --> NC["TcpServer::newConnection\n选 I/O loop、入 connections_"]
    NC -->|"runInLoop (eventfd 唤醒)"| CE["I/O loop: connectEstablished\ntie_ + enableReading()"]
    CE --> EP["epoll_wait 返回 POLLIN"]
    EP --> RD["InputBuffer::readFd (readv + 64K extrabuf)"]
    RD -->|"n > 0"| CD["LengthHeaderCodec::onMessage\n循环 peekInt32 直到不足一帧"]
    CD -->|"len > 65536 或 < 0"| SD["记录错误并 ::shutdown(SHUT_WR)"]
    CD -->|"完整帧"| SDIN["sendInLoop: 直写或追加 OutputBuffer"]
    SDIN -->|"越过 HWM / 达上限"| CAP["触发高水位告警 / 硬上限 forceClose"]
    SDIN -->|"有剩余"| EO["Channel::enableWriting() 监听 EPOLLOUT"]
    EO --> HW["handleWrite: 排空后 disableWriting()"]
    RD -->|"n == 0 (EOF) 或 RST/EPIPE"| HC["handleClose: kDisconnected + disableAll()"]
    CAP --> HC
    HC -->|"runInLoop 切回 base loop"| RM["removeConnectionInLoop\nconnections_.erase(name)"]
    RM -->|"queueInLoop 切回 I/O loop"| CDES["connectDestroyed: channel_.remove()"]
    CDES --> DTOR["最后 shared_ptr 释放 -> ~Conn close(fd)"]
```

### 1.1 上游源码路径与职责速查

阅读基准固定在 **Muduo `v2.0.2`**（[Week 02 导读](../00-primer.md)）：

| 层次与模块 | 负责边界与线程归属 | 最早排查的故障信号 | 上游位置 |
|---|---|---|---|
| `Acceptor` & `TcpServer::newConnection` | `base loop` 唯一 `accept`、轮询 `getNextLoop()`、把连接放入 `connections_` | 连不上、`accept` 所在线程不对、轮询未生效 | [Acceptor](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/Acceptor.cc#L55) · [TcpServer::newConnection](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpServer.cc#L71) |
| `EventLoop` & `EPollPoller` & `Channel` | `epoll_wait`、`eventfd` 跨线程唤醒、`kNew/kAdded/kDeleted`、回调期 `tie_` 保活 | CPU 100% 空转、跨线程任务延迟等于 poll 超时、回调内析构崩溃 | [EventLoop::loop](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/EventLoop.cc#L103) · [EPollPoller::poll](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/poller/EPollPoller.cc#L55) · [Channel::handleEvent](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/Channel.cc#L66) |
| `Buffer` & `LengthHeaderCodec` | `[prependable\|readable\|writable]` 布局、`readv` 两段读、长度检查与循环拆包 | 粘包/半包丢消息、短包未凑齐却提前消费 | [Buffer::readFd](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/Buffer.cc#L25) · [LengthHeaderCodec](https://github.com/chenshuo/muduo/blob/v2.0.2/examples/asio/chat/codec.h) |
| `TcpConnection`（收发/背压/生命周期） | 四态状态机、空闲直写/积压入队、`EPOLLOUT` 开关、高水位、`handleClose` → `connectDestroyed` | 写缓冲 OOM、帧错序、断连后 fd/map 泄漏 | [sendInLoop](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L139) · [handleRead](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L347) · [handleWrite](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L368) · [removeConnectionInLoop](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpServer.cc#L100) |

### 1.2 上游 `rg` 一键复查命令

```text
rg -n "void (EventLoop::loop|EventLoop::queueInLoop|EPollPoller::poll|Channel::handleEvent)" muduo/net
rg -n "void TcpServer::(newConnection|removeConnectionInLoop)" muduo/net/TcpServer.cc
rg -n "void TcpConnection::(connectEstablished|handleRead|sendInLoop|handleWrite|handleClose|connectDestroyed)" muduo/net/TcpConnection.cc
```

## 2. 六个机制如何互相影响

| 机制 | 单独看时的假设 | 组合后暴露的问题 | 本周结论 |
|---|---|---|---|
| [Day 08 Reactor](../day-008-reactor-echo/README.md) | 只要有就绪就分发，回调快进快出 | LT 模式下读没消费、写空未撤 `EPOLLOUT` 都会把整条 I/O loop 打满 100% | 事件分发与缓冲消费、`disableWriting()` 必须严格成对 |
| [Day 09 主从线程归属](../day-009-accept-and-io-loops/README.md) | 多线程就能彼此隔离、互不拖累 | 同一 `I/O loop` 上的慢回调或大循环仍会拖住同线程上的其他连接和定时器 | 线程只隔离不同 loop；慢连接需靠写上限与异步线程池防堵 |
| [Day 10 输入分帧](../day-010-buffer-and-framing/README.md) | 只负责把收到的完整帧交给业务 | 若对端只停读不发包或发完大包不收，压力会从输入侧反传到回显写侧 | 分帧层解决边界，内存与背压必须由写缓冲上限兜底 |
| [Day 11 写缓冲与背压](../day-011-write-buffer-backpressure/README.md) | 高水位只通知上层限流或暂停 | 若上层无法对恶意/死端暂停（如必须回显的协议），光告警不强踢仍会 OOM | 慢读先告警限流，不可恢复或达硬上限时直接 `handleClose` 驱逐 |
| [Day 12 唤醒与定时](../day-012-eventfd-and-timers/README.md) | 跨线程靠 `eventfd` 即时送达 | 连接销毁也借 `queueInLoop`，任何长回调都会顺带推迟断连清理与超时踢除 | 保持 I/O loop 短平快，销毁回调与定时器同享单线程安全 |
| [Day 13 生命周期](../day-013-tcp-connection-lifecycle/README.md) | 按 `map_erased -> connectDestroyed` 回收 | 正在写排空期间突然 `RST` 或被硬上限强踢时，必须同时停写、摘 `Channel`、清 `map` | 四态状态机 + 两段跨线程投递 + `shared_ptr` 统一覆盖正常/异常关闭 |

## 3. 综合实验：有界的多线程分帧回显服务

### 3.1 目标与组件拼接

实验代码位于 [`code/`](code/)，**零新增外部依赖**，直接将 Day 08–11 已实现的四个基础组件拼成一台完整的多线程分帧回显服务器 `FramedEchoServer`：

| 复用的本周模块 | 在本实验中的职责 | 代码位置 |
|---|---|---|
| Day 08 `Channel` / `EPollPoller` / `EventLoop` | 底层 `epoll` 多路复用、LT 事件分发、`tie_` 守卫 | [day-008 code](../day-008-reactor-echo/code/) |
| Day 09 `IoLoop` / `IoLoopThreadPool` | `base loop` + `eventfd` 跨线程调度 + 2 个工作 I/O 线程轮询 | [day-009 code](../day-009-accept-and-io-loops/code/) |
| Day 10 `InputBuffer` / `LengthHeaderCodec` | `::readv` 两段读 + 4 字节大端长度分帧（上限 `65536`） | [day-010 code](../day-010-buffer-and-framing/code/) |
| Day 11 `OutputBuffer` | 用户态输出缓冲、峰值统计、高水位与硬上限拦截 | [day-011 code](../day-011-write-buffer-backpressure/code/) |
| Day 14 `FramedEchoServer` / `FramedEchoConn` | 主线程分配连接，所属 I/O 线程负责分帧回显、记录高水位和处理超限关闭 | [服务端](code/framed_echo_server.cpp) · [单条连接](code/framed_echo_conn.cpp) |

#### 建议阅读顺序

1. 从 [`scenarios/framing.cpp`](code/scenarios/framing.cpp) 看客户端如何分三次发送 `hello`，再找到服务端的 `server.start()` 和 `base.loop()`。
2. 在 [`framed_echo_server.hpp`](code/framed_echo_server.hpp) 找到连接表和线程池，跟进 [`framed_echo_server.cpp`](code/framed_echo_server.cpp) 的 `handleAccept()`，看新连接如何交给目标 I/O 线程。
3. 对照 [`framed_echo_conn.hpp`](code/framed_echo_conn.hpp) 的输入、输出缓冲区，沿 [`framed_echo_conn.cpp`](code/framed_echo_conn.cpp) 的 `handleRead() → echoFrame() → sendInLoop()` 追踪回显。写不完时继续看 `handleWrite()`。
4. 对照 [默认配置](code/server_config.hpp) 和 [慢读实验](code/scenarios/slow_isolation.cpp) 的 `ServerConfig`，观察 `sendInLoop()` 在何时记录高水位、何时调用 `handleClose()`。
5. 用 [断连实验](code/scenarios/disconnect_cleanup.cpp) 追踪 `handleClose() → removeConnectionInLoop() → connectDestroyed()`，核对 `ConnSnapshot` 中的连接表移除、Channel 移除和析构标记。

命令行入口在 [`main.cpp`](code/main.cpp)，[`review_scenarios.cpp`](code/review_scenarios.cpp) 按参数选择实验。三组实验共用的客户端收发、组帧和快照打印代码集中在 [`scenario_support.hpp`](code/scenarios/scenario_support.hpp) 和 [`scenario_support.cpp`](code/scenarios/scenario_support.cpp)。

### 3.2 在系统临时目录构建并运行

```bash
(
    set -eu
    build=$(mktemp -d "${TMPDIR:-/tmp}/archdesign-day014-XXXXXX")
    trap 'rm -rf -- "$build"' EXIT
    cmake -S step2/week-02-muduo/day-014-framed-echo-lab/code -B "$build"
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
build=$(mktemp -d /tmp/archdesign-day014-XXXXXX)
cleanup() { rm -rf -- "$build"; }
trap cleanup EXIT
cmake -S /mnt/d/my_project/ArchDesign/step2/week-02-muduo/day-014-framed-echo-lab/code -B "$build"
cmake --build "$build" --parallel 2
cd "$build"
ctest --output-on-failure -V
"""
res = subprocess.run(['wsl', '-e', 'bash', '-s'], input=script.encode('utf-8'))
raise SystemExit(res.returncode)
'@ | python -
```

</details>

## 4. 破坏性实验与实测对照

### 4.1 实验 A · 多线程分帧回显基线 (`framed_echo_correctness`)

- **场景**：`io_threads = 2`，连接 #1 发送拆开的帧头（`2+2` B）与拆开的负载（`"hel"+"lo"`），再发送连续 2 帧 + 半个第 3 帧 + 剩余字节；连接 #2 发送 `"peer-2-ok"`。
- **实测输出**：
  - `framing conn=echo#1 accept_tid=1404 io_tid=1405 frames=4 peak_out=0 hwm_hits=0 pending_at_close=0 cap=0 map_erased=1 ch_removed=1 destroyed=1`
  - `framing conn=echo#2 accept_tid=1404 io_tid=1406 frames=1 peak_out=0 hwm_hits=0 pending_at_close=0 cap=0 map_erased=1 ch_removed=1 destroyed=1`
- **结论**：两条连接都在 `base_tid=1404` 完成 `accept`，分别轮询分配到 `1405` 和 `1406` 两个独立 I/O 线程，拆包与粘包共 5 条帧按精确顺序回显，结束时均完成三步回收。

### 4.2 实验 B · 慢读阻塞与写缓冲上限驱逐 (`slow_reader_isolation_and_cap`)

- **注入方式**：`io_threads = 2`，`high_water_mark = 64 KiB`，`max_output_bytes = 256 KiB`，双端 `SO_SNDBUF`/`SO_RCVBUF = 16 KiB`。`echo#1`（停读客户端）连续发送 `12 × 32 KiB` 大帧但从不调用 `recv()`；同时另一线程上的 `echo#2` 正常发送并接收 5 帧 `"health-0" .. "health-4"`。
- **实测输出**：
  - `slow_isolation conn=echo#1 accept_tid=1408 io_tid=1409 frames=10 peak_out=270376 hwm_hits=1 pending_at_close=270376 cap=1 map_erased=1 ch_removed=1 destroyed=1`
  - `slow_isolation conn=echo#2 accept_tid=1408 io_tid=1410 frames=5 peak_out=0 hwm_hits=0 pending_at_close=0 cap=0 map_erased=1 ch_removed=1 destroyed=1`
  - `slow_isolation healthy_ok=1 healthy_max_ms=0`
- **结论**：`echo#1` 在第 10 帧时写缓冲达到 `270,376 B`（越过 `64 KiB` 触发 `hwm_hits=1`，达到 `256 KiB` 硬上限 `cap=1`），服务端主动调用 `handleClose()` 将其驱逐并彻底回收（`map_erased=1 ch_removed=1 destroyed=1`）；期间分配在 `IO2`（`1410`）上的健康连接 `echo#2` 全部 5 帧毫秒级回显成功（`healthy_max_ms=0`），零积压零卡顿。

### 4.3 实验 C · 排空途中突然 `RST` 断连清理 (`disconnect_while_draining_cleanup`)

- **注入方式**：`io_threads = 2`，`high_water_mark = 32 KiB`，`max_output_bytes = 1024 KiB`。`echo#1` 停读并发送 `6 × 32 KiB` 帧使服务端写缓冲积压 `> 64 KiB`，随后设置 `SO_LINGER{1, 0}` 立即关闭 socket（触发 TCP `RST`），检验回收后再新建健康探针连接 `echo#2`。
- **实测输出**：
  - `disconnect_cleanup conn=echo#1 accept_tid=1412 io_tid=1413 frames=6 peak_out=163864 hwm_hits=1 pending_at_close=163864 cap=0 map_erased=1 ch_removed=1 destroyed=1`
  - `disconnect_cleanup active_after_rst=0 probe_reply=still-alive`
  - `disconnect_cleanup conn=echo#2 accept_tid=1412 io_tid=1414 frames=1 peak_out=0 hwm_hits=0 pending_at_close=0 cap=0 map_erased=1 ch_removed=1 destroyed=1`
- **结论**：即使在 `outputBuffer_` 尚余 `163,864 B` 待写字节时突然 `RST`，连接仍可靠走完 `handleClose` → `map_erased=1` → `ch_removed=1` → `destroyed=1`，`active_after_rst=0` 无泄露，后续连接恢复正常服务。

### 4.4 故障诊断速查表（最早可观测信号）

| 故障模式 | 最早能看到异常的日志/指标/中间状态 | 对应上游定位点 |
|---|---|---|
| 空闲或写完后 CPU 100% 空转 | `EpollPoller` `poll_calls` 激增、`Channel::revents` 固定为 `IN` 或 `OUT` | `handleWrite` 未调 `disableWriting()`，或 `handleRead` 未读走数据 |
| 分帧错位或坏包吞内存 | `ReadRecord.before / after` 异常不归零，或无 `ERROR Invalid length` 拦截 | `LengthHeaderCodec::onMessage` 提前 `retrieve` 或缺少 `kMaxMessageLen` |
| 慢读拖垮内存 (OOM) | `peak_output_bytes` 持续走高、`hwm_hits` 触发但无 `closed_by_cap` 或暂停 | `TcpConnection::sendInLoop` 未接 `highWaterMarkCallback_` 与硬上限强踢 |
| 同一 loop 内健康连接尾部延迟飙升 | 同一 `io_tid` 下多个连接耗时同时拉长、`doPendingFunctors` 延迟升高 | 该 `io_tid` 上存在慢回调或同步阻塞调用 |
| 断连后 fd / 内存泄漏 | `map_erased == 0`、`ch_removed == 0` 或 `destroyed == 0`（`activeConnectionCount > 0`） | 遗漏 `removeConnectionInLoop`、漏掉 `queueInLoop(connectDestroyed)` 或外部闭包死抓 `shared_ptr` |

**验证范围**：2026-12-10 在本机 WSL2 Ubuntu 20.04（Linux 6.6.87 / GCC 9.4.0 / CMake 3.16.3）上以 `-Wall -Wextra` 无警告编译通过，CTest **3/3** 全部通过（耗时 0.08s），临时构建目录已自动清理。因实验直接调用 Linux `epoll`、`eventfd` 与 `readv`，未在原生 Windows 运行。

## 5. 变更评审练习

**评审提案**：一位同事在排查一次性能压测后提交了以下两项修改的 PR：
1. 为了简化 `FramedEchoConn` 内存控制，删掉 `max_output_bytes` 硬上限与 `highWaterMark` 统计，理由是“TCP 自带滑动窗口流控，不会有问题”；
2. 为了让任意线程都能直接增删 `connections_`，在 `connections_` 外面套一把全局 `std::mutex`，并让 `I/O loop` 在 `handleClose()` 内部直接加锁擦除 `connections_`、当场调用 `connectDestroyed()`。

**作为评审人，请回答以下问题**：
1. **两条改动各自破坏了本周哪两条核心不变量？**
   - 改动 1 混淆了“内核 TCP 发送缓冲受 `rwnd`/`SO_SNDBUF` 有界”与“用户态 `OutputBuffer` 默认无界”的区别：当对端停读时，内核流控只会让 `::write` 返回短写或 `EWOULDBLOCK`，进而把所有未写出字节无限推进用户态堆内存直至 OOM。
   - 改动 2 破坏了“连接映射表归 `base loop` 所有、绝不在 `Channel::handleEvent()` 调用栈内移除自身 `Channel`”的不变量：在 `handleClose()` 内同步调用 `connectDestroyed()` 会直接触发 `Channel::~Channel` 或 `EpollPoller` 对在途 `activeChannels_` 的生命周期冲突；加锁删表还会让 `base loop` 退出析构或新连接插入产生锁竞争。
2. **用本实验的哪两个用例和断言能立刻拒绝该 PR？**
   - 改动 1：运行 `slow_reader_isolation_and_cap`——取消硬上限后 `echo#1` 不会再出现 `cap=1` 与 `destroyed=1`，而是把 12 帧全部吃进用户态缓冲导致测试等待驱逐超时失败；
   - 改动 2：在 `disconnect_while_draining_cleanup` 加上 `io_threads = 0`（单线程）或并发连接关闭检查 `Channel::event_handling_` 断言即可当场抓出在回调栈内摘除 `Channel` 的违规。

## 6. 本周模式卡片

| 模式 | 解决什么问题 | 代价与限制 | 不适用场景 |
|---|---|---|---|
| One loop per thread + `eventfd` | 消除连接内部读写锁，用队列跨线程安全交接状态 | 阻塞回调会拖慢同线程所有连接与定时器 | 极重 CPU 计算未拆出独立线程池的业务 |
| 三态 `Poller` 索引 + `tie_` 守卫 | 安全开关 `EPOLLIN`/`EPOLLOUT`，防止回调内销毁引发 UAF | 每条连接依赖 `shared_ptr` 与 `weak_ptr` 生命周期契约 | 栈分配连接对象或允许随时强删句柄的引擎 |
| `[prependable\|readable\|writable]` + `readv` | 单缓冲兼顾自动扩容、零移位加头与分帧状态保留 | 遇到恶意大包头须配合上限与停读/强关闭 | 固定定长二进制流（不需要动态分帧） |
| 写缓冲上升沿高水位 + 硬上限强踢 | 防止慢客户端/死连接拖垮服务内存，保住正常流量 | 硬上限强踢会断开超慢合法客户端，需按业务选阈值 | 允许无限缓存离线消息的持久化队列网关 |

## 7. 迁移到自己的项目

- [ ] **接口与上限**：明确每条连接的输入最大帧长与输出缓冲硬上限，不让用户态队列无界膨胀。
- [ ] **线程与所有权**：把 socket 读写和 `Poller` 增删严格锁死在单一归属线程；外部调用统一经由安全异步队列进入。
- [ ] **故障注入测试**：至少包含“拆包/粘包”“慢读端触发限流/强踢”“排空途中突然 `RST` 回收”三类自动化集成测试。
- [ ] **观测与回滚**：暴露 `active_connections`、`peak_output_bytes`、`high_water_hits`、驱逐计数与 `loop` 单轮耗时直方图；新上限策略先以告警模式灰度再切强踢。

## 8. 练习与自测题

**练习**

1. **基础**：在 [`scenarios/slow_isolation.cpp`](code/scenarios/slow_isolation.cpp) 的 `scenario_slow_isolation` 中把 `io_threads` 改成 `1`（慢连接与健康连接共用同一个 `I/O loop`），观察并解释 `healthy_max_ms` 与整体行为发生了什么变化。
2. **进阶**：在 `FramedEchoConn` 中去掉 `max_output_bytes` 强踢，改用 Day 11 的“高水位暂停读取（`channel_.disableReading()`）+ 写空恢复读取（`enableReading()`）”实现流量背压，验证慢连接是否会靠 TCP 窗口把压力反推回对端。
3. **挑战**：引入 Day 12 的 `TimerQueue`，为 `FramedEchoServer` 增加“空闲连接 5 秒无收发自动 `shutdown()` + 半关闭 2 秒超时 `forceClose()`”，并在 `disconnect_cleanup` 里注入一个不发不收的僵尸客户端验证其按时回收。

**自测题**

<details>
<summary>点击展开答案</summary>

1. **为什么高水位触发并强踢慢连接后，还需要跑 `removeConnection` → `connectDestroyed` 两条跨线程步骤？**
   **答案**：`connections_` 由 `base loop` 拥有，而 `Channel` 挂在 `I/O loop` 的 `epoll` 上；先回到 `base loop` 摘除全局映射防止新查找到它，再切回 `I/O loop` 从 `Poller` 安全移除 `Channel`，保证两边都不需要互斥锁也能清理干净。
2. **`InputBuffer` 和 `OutputBuffer` 在一条回显连接里分别解决什么问题？**
   **答案**：`InputBuffer` 解决“内核交付字节数不等于完整应用消息”的问题（保留半帧直到凑齐）；`OutputBuffer` 解决“应用发送字节数超过内核当下可写空间”的问题（保留短写剩余直到 `EPOLLOUT` 排空）。
3. **排空途中收到对端 `RST` 时，为什么把 `OutputBuffer` 残余字节丢弃而不报错重连？**
   **答案**：`RST` 表示对端传输层已不存在或强制重置，用户态残余字节不可能再送达同一条 TCP 流；保留或重发只会白白浪费内存并持续触发无效错误事件。

</details>

## 9. 我仍然不确定的地方与下周预习

**带入下周的问题**

1. 当需要做优雅重启（替换二进制或重载配置，不停服不断开旧的长连接）时，单进程的 `TcpServer` 显然不够——如果交由 `master` 进程 fork 出新一代 `worker` 进程，新旧两代 `worker` 怎样共享监听 socket、各自什么时候退出？
2. C 语言写的 NGINX 没有 C++ 的 `shared_ptr` 和 RAII，它是如何靠请求内存池和 cleanup 回调在异步阶段间避免句柄和内存泄漏的？

**下周预习（Week 03 · NGINX）**

- **主题**：[Step 2 路线图 · W3 NGINX](../../ROADMAP.md#w3--nginx)（C 语言，从进程模型与异步请求推进拆解反向代理）。
- **先读**：Day 15 · Master、worker 与配置重载（`graceful-reload`）。
- **带着问题**：向旧 NGINX master 发送平滑重载信号后，正在传输大文件的慢请求和刚建连的新请求分别落到哪一代 worker 里？旧 worker 满足什么条件才会退出？
