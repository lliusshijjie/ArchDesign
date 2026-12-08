---
day: "11"
week: 2
delivered_on: "2026-12-07"
title: "非阻塞发送、写缓冲与背压"
tool: "Muduo v2.0.2"
source:
  - "muduo/net/TcpConnection.cc: TcpConnection::sendInLoop, handleWrite, shutdownInLoop"
  - "muduo/net/TcpConnection.h: HighWaterMarkCallback, WriteCompleteCallback"
  - "muduo/net/Buffer.h: OutputBuffer layout"
  - "examples/simple/chargen/chargen.cc: writeCompleteCallback driven streaming"
patterns:
  - "空闲时直写、积压时入队保序"
  - "EPOLLOUT 按需开启、写空即撤"
  - "上升沿高水位告警与 writeComplete 恢复"
  - "fatal write error 短路缓冲避免死等"
prerequisites:
  - "Day 08 从 TCP 回显追 Reactor"
  - "Day 10 输入 Buffer 与 TCP 消息分帧"
estimated_minutes: 105
primary_language: "C++20"
environment: "Linux / WSL2"
---

# Day 11 · 非阻塞发送、写缓冲与背压

> 内核 TCP 发送缓冲是有限的。当对端读得慢导致 `write` 只写出一部分或返回 `EWOULDBLOCK` 时，Muduo 把剩余字节追加进用户态 `outputBuffer_` 并注册 `EPOLLOUT`；用户态缓冲默认无上限，必须靠 `highWaterMarkCallback_` 与 `writeCompleteCallback_` 把背压传给生产者。

## 0. 工程问题与运行前预测

一个推送服务向客户端持续发送大块响应。上线后遇到两类事故：

1. 个别移动客户端网络差或停读，服务端进程内存一路涨到被 OOM Killer 杀掉，而其他正常客户端的连接本身并无积压。
2. 另一版“修复”在发送完成后忘了关掉 `EPOLLOUT` 关注，结果连接虽然没再涨内存，I/O 线程的 CPU 却在空闲期持续 100% 空转。

沿着一次 `conn->send()` 到内核写满再恢复的完整执行路径，今天回答四个问题：

1. `write()` 只写出一部分字节或返回 `EWOULDBLOCK` 时，剩余字节放在哪里，什么时候再发？
2. 为什么 `outputBuffer_` 已经非空时，后续的 `sendInLoop` 绝对不能再尝试直接 `::write()`？
3. 高水位回调 `highWaterMarkCallback_` 为什么只在“向上越过阈值”那一刻触发，而不是每次追加都触发？
4. 如果 `handleWrite()` 把 `outputBuffer_` 写空后忘了调用 `channel_->disableWriting()`，会发生什么？

### 运行前预测

| 问题 | 先写出你的预测 |
|---|---|
| 向对端连续发 `1 MiB`（`16 × 64 KiB`），高水位设为 `128 KiB`，对端在突发期间完全停读 | `highWaterMarkCallback_` 会被调用几次？`outputBuffer_` 峰值大约是多少？ |
| 在上述停读期间开启“高水位暂停 + `writeComplete` 恢复”背压 | `outputBuffer_` 峰值能被压到多少以内？ |
| `outputBuffer_` 里还有未发完的 `'A'`，此时对端读走 32 KiB 腾出内核缓冲，业务层接着 `send("TAIL")` | 如果跳过“队列非空禁止直写”检查直接 `::write`，结果会怎样？ |
| 在 `handleWrite()` 写空后漏掉 `disableWriting()` | 下一轮空闲 `epoll_wait` 会休眠还是立即返回？ |

## 1. 设计背景与约束

### 1.1 非阻塞 socket 为什么必然出现“短写”

TCP 是面向字节流且带流量控制的协议。发送方调用 `::write(fd, buf, len)` 只是把字节拷进内核的发送缓冲区（受 `SO_SNDBUF` 和对端通告的接收窗口 `rwnd` 限制）。在非阻塞 I/O 模型下，如果业务一次性发送 `64 KiB` 或 `1 MiB`，而内核发送缓冲此刻只剩 `16 KiB` 空位：

- `::write()` 不会阻塞等待对端确认，而是只拷走 `16 KiB` 并返回 `nwrote = 16384`（**短写，Short Write**）；
- 若内核缓冲已经完全满，则直接返回 `-1` 并置 `errno = EAGAIN` / `EWOULDBLOCK`。

Reactor 线程绝不能在 `::write()` 上阻塞或原地死等，否则同一条 `EventLoop` 上的其他健康连接会被整条卡死。因此网络库必须把未发完的 `remaining` 字节暂存在连接自己的用户态 `outputBuffer_` 中，等到内核通过 `EPOLLOUT` 通知可写时再继续推进。

### 1.2 为什么用户态写缓冲需要应用层背压

内核缓冲有固定上界，而用户态 `std::vector<char>` 支持动态扩容。如果慢客户端一直不读，业务层仍源源不断 `conn->send()`，压力只是从内核转移到了进程堆内存，最终演变成 OOM。Muduo 没有在底层强行丢弃 TCP 数据（TCP 流丢任意字节会破坏整个连接协议边界），而是提供两把控制信号交给业务：

- **`highWaterMarkCallback_`（高水位告警）**：当积压跨过阈值时通知上层“停止产生新数据”或“直接断开慢连接”；
- **`writeCompleteCallback_`（写空通知）**：当所有积压全部写入内核、缓冲区归零时通知上层“可以继续发送下一批”。

## 2. 架构、数据流与状态

```mermaid
flowchart TD
    S["sendInLoop(data, len)"] --> G{"!channel_.isWriting() 且 outputBuffer_ 为空?"}
    G -->|是| W["尝试直接 ::write(fd, data, len)"]
    G -->|否: 已有积压| Q["跳过直写，直接追加到 outputBuffer_"]
    W -->|remaining == 0| WC1["触发 writeCompleteCallback_"]
    W -->|EPIPE / ECONNRESET| FE["faultError = true，放弃入队"]
    W -->|短写或 EWOULDBLOCK| HWM{"oldLen < HWM 且 oldLen + remaining >= HWM?"}
    Q --> HWM
    HWM -->|是| HW["触发 highWaterMarkCallback_"]
    HWM -->|否| AP["append 剩余字节并 enableWriting()"]
    HW --> AP
    AP -->|内核触发 EPOLLOUT| HWCB["handleWrite(): ::write(outputBuffer_)"]
    HWCB -->|retrieve(n) 后仍非空| WAIT["继续等待下一次 EPOLLOUT"]
    HWCB -->|outputBuffer_ 写空| DW["channel_.disableWriting()"]
    DW --> WC2["触发 writeCompleteCallback_"]
    DW -->|若 state_ == kDisconnecting| SD["调用 shutdownInLoop() 发 FIN"]
```

### 2.1 发送路径上的关键状态与不变量

| 状态 / 字段 | 持有者 | 维护的不变量 |
|---|---|---|
| `outputBuffer_` | `TcpConnection` | 存放“已提交给连接但尚未写入内核 socket”的字节，严格按发送调用的 FIFO 顺序排列 |
| `channel_->isWriting()` | `Channel` (`events_ & POLLOUT`) | 当且仅当 `outputBuffer_.readableBytes() > 0` 时为真；写空后必须立刻 `disableWriting()` |
| `highWaterMark_` | `TcpConnection`（默认 64 MiB） | 只在积压从 `< highWaterMark_` 向上跨过 `>= highWaterMark_` 的上升沿触发回调，不重复刷屏 |
| `faultError` | `sendInLoop` 局部变量 | 遇到 `EPIPE` / `ECONNRESET` 致命错误时阻止把未发送字节再塞进 `outputBuffer_` 并开启 `EPOLLOUT` |

## 3. Muduo `v2.0.2` 源码关键路径

固定追踪 **Muduo `v2.0.2`** 的 [TcpConnection.cc](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc) 与 [chargen.cc](https://github.com/chenshuo/muduo/blob/v2.0.2/examples/simple/chargen/chargen.cc)。

### 3.1 `TcpConnection::sendInLoop`：快速直写与入队边界

业务调用 `conn->send()` 会把任务转到所属 I/O 线程执行 [`TcpConnection::sendInLoop`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L139)：

1. **连接态检查**：若 `state_ == kDisconnected` 直接返回并记告警。
2. **直写条件**：只有 `!channel_->isWriting() && outputBuffer_.readableBytes() == 0` 同时成立时，才允许直接调 `sockets::write`。如果此时直接写了且 `remaining == 0`，就通过 `loop_->queueInLoop` 异步派发 `writeCompleteCallback_`。
3. **错误分类**：若 `nwrote < 0`，先清 `nwrote = 0`。`errno == EWOULDBLOCK` 是正常的非阻塞背压，不作为错误；而 `EPIPE` 或 `ECONNRESET` 说明连接已坏，把 `faultError` 置为 `true`。
4. **上升沿高水位检测与入队**：只有 `!faultError && remaining > 0` 才进入排队分支。先读 `oldLen = outputBuffer_.readableBytes()`，判断 `oldLen + remaining >= highWaterMark_ && oldLen < highWaterMark_`，满足则在 `loop_->queueInLoop` 排入 `highWaterMarkCallback_`；随后 `outputBuffer_.append(...)`，并在 `!channel_->isWriting()` 时调用 `channel_->enableWriting()`。

> 注：上游用 `queueInLoop` 异步派发高水位和写完成回调，防止用户在回调里又 `send` 或 `shutdown` 时产生重入锁/状态交错（详见 Day 12 的 `doPendingFunctors`）。

### 3.2 `TcpConnection::handleWrite`：LT 模式下的排空与撤回

当内核 TCP 发送缓冲腾出空间、`epoll_wait` 返回 `POLLOUT` 时，[`TcpConnection::handleWrite`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L368) 被唤醒：

1. 检查 `channel_->isWriting()`，调用 `sockets::write(channel_->fd(), outputBuffer_.peek(), outputBuffer_.readableBytes())` 把缓冲区头部连续可读数据尽量一次写入内核。
2. 若 `n > 0`：调用 `outputBuffer_.retrieve(n)` 推进读指针。
3. **写空收尾**：一旦 `outputBuffer_.readableBytes() == 0`：
   - 立刻调用 `channel_->disableWriting()`（在 LT 模式下把 `POLLOUT` 从内核撤下，否则下一步 `epoll_wait` 会立即返回导致 CPU 100%）；
   - 若注册了 `writeCompleteCallback_`，投入 `queueInLoop` 通知上层；
   - 若此前业务已调用过 `shutdown()`（使状态处于 `kDisconnecting`），此时所有已发送数据终于进内核，立即执行 [`shutdownInLoop()`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TcpConnection.cc#L205) 发送 TCP `FIN`（Day 13 重点追踪）。

### 3.3 高水位与写完成怎样配合流控

在官方 [`ChargenServer`](https://github.com/chenshuo/muduo/blob/v2.0.2/examples/simple/chargen/chargen.cc) 示例中，服务端连接建立时先发送一块数据，接着把 `onWriteComplete` 挂到 `setWriteCompleteCallback`：只有上一块全部排空触发 `writeCompleteCallback_` 时，才发下一块。这种“由写完成驱动的发包循环”天然把单连接缓冲压在 O(单块大小)，慢客户端只会拖慢它自己的发包节拍，不会撑爆服务端内存。

### 3.4 上游 `rg` 快速定位

在 Muduo `v2.0.2` 源码根目录可用下列命令定位全部关键分支与 `SIGPIPE` 处理：

```text
rg -n "void TcpConnection::(sendInLoop|handleWrite|shutdownInLoop)" muduo/net/TcpConnection.cc
rg -n "highWaterMark|writeCompleteCallback" muduo/net/TcpConnection.* examples/simple/chargen
rg -n "IgnoreSigPipe" muduo/net/EventLoop.cc
```

## 4. 可迁移的设计技巧

| 技巧 | 收益 | 代价与适用边界 |
|---|---|---|
| 空队列时直写 + 有积压时强制入队 | 低负载下零用户态拷贝与一次 `epoll_ctl` 省去延迟，高负载下严格保序 | 必须始终由同一 I/O 线程串行访问 `outputBuffer_` |
| `EPOLLOUT` 按需开启、写空即撤 | 兼顾 LT 语义的简单性与空闲零 CPU 占用 | 多一次 `EPOLL_CTL_MOD/DEL` 系统调用；极高频率小包如果一直有积压会自动保持开启 |
| 上升沿触发高水位告警 | 连接从正常滑入拥堵只通知一次，避免每次追加都刷爆限流逻辑 | 需要配套在 `writeCompleteCallback_` 恢复生产，或结合定时/硬上限断开死连接 |
| 致命写错误短路入队 | 避免往已重置/半关闭破损 socket 里继续积压无效字节并空转 `EPOLLOUT` | 必须忽略进程级 `SIGPIPE`（`SIG_IGN`），否则 `EPIPE` 会直接杀掉整个服务进程 |

## 5. 反例、故障定位与变更评审练习

### 5.1 常见反例

| 看起来能跑的做法 | 实际问题 | 正确做法 |
|---|---|---|
| 在 `handleWrite()` 写空后忘了 `disableWriting()` | socket 发送缓冲空闲时永远处于 `POLLOUT` 就绪，I/O 线程 100% 忙等 | `readableBytes() == 0` 时立刻 `disableWriting()` |
| `outputBuffer_` 非空时，为了“低延迟”仍直接 `::write()` 新包 | 若内核刚好腾出一点空间，新包会插队到 `outputBuffer_` 旧字节前面，协议帧彻底损坏 | 只要 `isWriting()` 或 `readableBytes() > 0`，新数据必须只追加到队列尾部 |
| 高水位条件写成 `oldLen + remaining >= highWaterMark_` | 越线后每次 `send` 都重复触发高水位回调，引发告警或重复动作风暴 | 增加 `oldLen < highWaterMark_` 检查，仅在上升沿触发 |
| 只设高水位回调日志告警，既不暂停生产也不设硬上限断连 | 慢客户端照样把用户态堆内存吃满导致 OOM | 组合“高水位暂停 + `writeComplete` 恢复”或“硬上限 `forceClose()`” |

### 5.2 用现象决定第一个断点

| 线上现象 | 第一个排查点 | 期望看到的证据 |
|---|---|---|
| 连接无新流量但 I/O 线程 CPU 100% | `TcpConnection::handleWrite` 的 `readableBytes() == 0` 分支 | 是否漏调 `channel_->disableWriting()`，或 `events_` 仍含 `POLLOUT` |
| 慢客户端导致进程 RSS 持续上涨 | `TcpConnection::sendInLoop` 的 `highWaterMark_` 与 `outputBuffer_.readableBytes()` | 是否未设置 `highWaterMarkCallback_`，或上层收到回调后仍在继续 `send()` |
| 对端偶发收到字节错位或乱序帧 | `sendInLoop` 入口守卫 `!channel_->isWriting() && outputBuffer_.readableBytes() == 0` | 是否存在绕过队列的直写，或跨线程未切回所属 loop 线程直接写 |
| 往刚断开客户端写数据时进程直接退出（退出码 141） | 进程初始化时的 `SIGPIPE` 信号处理 | 是否遗漏 `signal(SIGPIPE, SIG_IGN)`（Muduo `IgnoreSigPipe`） |

### 5.3 变更评审练习

**评审提案**：一位同事提了一个 PR，声称为了降低尾部延迟和减少 `epoll_ctl` 开销，做了两处修改：
1. 在 `sendInLoop` 中去掉 `!channel_->isWriting() && outputBuffer_.readableBytes() == 0` 判断，每次 `send` 都先直接调 `::write()`，写不完的部分再 append；
2. 连接建立时就永久 `enableWriting()`，并且 `handleWrite()` 写空后不再调用 `disableWriting()`。

**请指出**：
1. **破坏了哪两条核心不变量？**
   - 改动 1 破坏了“TCP 输出流严格按 `send` 调用顺序发送（FIFO）”的不变量：当 `outputBuffer_` 仍有未排空的前序数据时，如果客户端恰好读走一点数据使内核缓冲有空位，新调用的 `::write()` 会把后发的消息直接插队写进 socket，导致字节流交错。
   - 改动 2 破坏了“LT 模式下只在有待发数据时才关注 `EPOLLOUT`”的不变量：socket 发送缓冲绝大部分时间可写，永久开启 `EPOLLOUT` 会让 `epoll_wait` 在完全无事可做时瞬间返回，I/O 线程 100% 空转。
2. **用哪个最小实验能稳定抓出这两个问题？**
   - 对改动 1：先让客户端停读并发送 `512 KiB` 填充使 `outputBuffer_` 积压，再让客户端读走 `32 KiB` 腾出内核缓冲，紧接着发 `"TAIL-MARKER-1234"`——交错发生时标记不再位于流末尾（对应本课实验 C 的 `fifo_order`）。
   - 对改动 2：正常发完后保持连接空闲并调用一次带超时的 `runOnce(20)`——若未关闭 `EPOLLOUT`，`runOnce(20)` 会立刻返回 `1`（而不是 `0`）。

## 6. C++20 Linux 实验与实测结果

### 6.1 模块拆分与职责

实验位于 `code/`，直接复用 Day 08 的 `channel.cpp`、`epoll_poller.cpp` 与 `event_loop.cpp`（不修改 Day 08 源码，不依赖 Boost），单文件均不超过 370 行：

| 文件 | 职责 |
|---|---|
| `code/output_buffer.hpp` / `code/output_buffer.cpp` | `[prependable \| readable \| writable]` 连续写缓冲、内部腾挪与扩容、峰值记录 |
| `code/buffered_connection.hpp` / `code/buffered_connection.cpp` | 复刻 `sendInLoop`、`handleWrite`、上升沿高水位、`writeComplete` 与 `faultError` 统计 |
| `code/backpressure_scenarios.hpp` / `code/backpressure_scenarios.cpp` | 固定 `1 MiB` 负载与小 socket 缓冲夹具，驱动 3 组对照实验并断言 |
| `code/main.cpp` | 命令行参数解析与场景分发 |

### 6.2 在系统临时目录构建并运行

在 Linux 或 WSL2 的仓库根目录运行（测试结束后通过 `trap` 自动清理临时目录）：

```bash
(
    set -eu
    build=$(mktemp -d "${TMPDIR:-/tmp}/archdesign-day011-XXXXXX")
    trap 'rm -rf -- "$build"' EXIT
    cmake -S step2/week-02-muduo/day-011-write-buffer-backpressure/code -B "$build"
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
build=$(mktemp -d /tmp/archdesign-day011-XXXXXX)
cleanup() { rm -rf -- "$build"; }
trap cleanup EXIT
cmake -S /mnt/d/my_project/ArchDesign/step2/week-02-muduo/day-011-write-buffer-backpressure/code -B "$build"
cmake --build "$build" --parallel 2
cd "$build"
ctest --output-on-failure -V
"""
res = subprocess.run(['wsl', '-e', 'bash', '-s'], input=script.encode('utf-8'))
raise SystemExit(res.returncode)
'@ | python -
```

</details>

### 6.3 实测 A · 正常读 vs 慢读 (`normal_vs_slow_reader`)

固定发送 `1,048,576 B`（`16 × 64 KiB`），高水位阈值 `128 KiB`（`131,072 B`），双端限制内核缓冲 `16 KiB`：

| 模式 | 总发送字节 | 写缓冲峰值 `peak_buf` | 短写次数 | `handleWrite` 次数 | 高水位回调 | 写完成回调 | 排空后空闲 `runOnce(20)` |
|---|---:|---:|---:|---:|---:|---:|---:|
| 正常全速读 (`normal`) | 1,048,576 | 65,536 | 43 | 55 | **0** | 16 | 0 |
| 突发停读后慢读 (`slow`) | 1,048,576 | **1,015,808** | 62 | 62 | **1** | 1 | 0 |

- 正常全速读时，写缓冲峰值始终压在 `64 KiB`（低于 `128 KiB` 高水位线），`hwm_calls=0`；
- 对端突发停读时，内核很快打满，后续 `1,015,808 B` 全部涌入用户态 `outputBuffer_`，**只在首次跨过 `128 KiB` 时触发 1 次高水位回调**；排空写完后 `disableWriting()` 使空闲轮 `idle_after=0`，无空转。

### 6.4 实测 B · 高水位背压限流与硬上限断连 (`high_water_backpressure`)

| 子实验 | 策略 | 发送总字节 | `peak_buf` | 关键事件与状态 |
|---|---|---:|---:|---|
| A · 高水位暂停 + `writeComplete` 恢复 | 跨过 `128 KiB` 停发，写空后恢复 | 1,048,576 | **163,840** | `pause_count=7`, `resume_count=7`, `hwm_calls=7`, `write_complete=8` |
| B · 硬上限强断连 | 积压达到 `256 KiB` 调 `forceClose()` | — | **294,912** | `closed_on_cap=1`, `connected=0`, `is_writing=0`, `channels=0` |

对比实测 A 慢读无背压的 `1,015,808 B` 峰值，开启高水位暂停后，同一 `1 MiB` 负载在同样慢读端下的内存峰值从 ~992 KiB 降到了 `160 KiB`（紧贴 `128 KiB + 单块余量`）。对于完全不读的死连接，硬上限在刚超过 `256 KiB` 时果断断连并摘除 `Channel`。

### 6.5 实测 C · 积压期间保序与 `RST`/`EPIPE` 错误短路 (`order_and_fault_error`)

- **`fifo_order`**：先发 `512 KiB` 的 `'A'` 使 `outputBuffer_` 积压，再让客户端读走 `32 KiB`（socket 重新可写但 `outputBuffer_` 仍非空），随后发送 `"TAIL-MARKER-1234"`（16 B）。实测 `skipped_direct=1`（主动跳过直写、走队列追加），最终收到 `total_recv=524304`，`order_ok=1`（结尾 16 字节严格为标记）。
- **`rst_fault`**：客户端设置 `SO_LINGER{1, 0}` 后关闭发送 TCP `RST`，服务端先 `poll` 观测到 `revents=8216`（含 `POLLERR | POLLHUP | POLLRDHUP`），此时调用 `conn.send(64 KiB)` 观测到 `fault_errors=1`、`output_bytes=0`、`is_writing=0`——致命错误没有把 64 KiB 数据塞进缓冲区。

**验证范围**：2026-12-07 在本机 WSL2 Ubuntu 20.04（Linux 6.6.87 / GCC 9.4.0 / CMake 3.16.3）上以 `-Wall -Wextra` 无警告编译通过，CTest **3/3** 全部通过（耗时 0.28s），临时构建目录已自动清理。因实验直接调用 Linux `epoll` 与 POSIX socket，未在原生 Windows 运行。

## 7. 迁移到自己的网络服务

```text
[ ] outputBuffer_ 非空时，是否严格禁止跳过队列直接 write？
[ ] write 写空缓冲区后，是否立即调用了 disableWriting() 撤回 EPOLLOUT？
[ ] 高水位回调是否只在上升沿（oldLen < HWM && oldLen + rem >= HWM）触发？
[ ] 是否有硬上限（单连接最大写缓冲字节数）兜底完全不读的客户端？
[ ] 进程启动时是否忽略了 SIGPIPE，且遇到 EPIPE/ECONNRESET 时不再往写缓冲塞数据？
[ ] 是否按连接/loop 监控了写缓冲字节峰值、高水位触发次数与 EPOLLOUT 回调次数？
```

## 8. 练习

1. **基础**：在 `scenario_backpressure_cap` 的子实验 A 中，把高水位从 `128 KiB` 调到 `64 KiB`（与单块大小相同），预测并实测 `pause_count` 和 `peak_buf` 的变化。
2. **进阶**：在 `BufferedConnection::handleWrite()` 里暂时注释掉 `channel_.disableWriting()`，运行 `normal_vs_slow_reader` 观察 `idle_after` 和 `handle_write_calls` 如何变化，验证 LT 下漏撤 `EPOLLOUT` 的空转现象。
3. **挑战**：给 `BufferedConnection` 补充延迟关闭状态 `kDisconnecting`（实现 `shutdown()`：若 `isWriting()` 为真先不 `::shutdown(fd_, SHUT_WR)`，等 `handleWrite()` 把 `outputBuffer_` 写空后再关闭写端），并写一个场景验证客户端收齐全部 `1 MiB` 后才收到 EOF。

## 9. 自测题

<details>
<summary>点击展开答案</summary>

1. **为什么 `sendInLoop` 在 `outputBuffer_` 非空时必须跳过直写？**
   **答案**：只要 `outputBuffer_` 里还有早先没发完的字节，直接调用 `::write()` 就可能把新数据插在旧数据前面发出，破坏 TCP 字节流的先入先出顺序。
2. **为什么慢读测试中 `ewouldblock=0`，只有 `short_writes=62`？**
   **答案**：第一次 `send` 时内核缓冲尚未满，`::write` 发生短写并开启了 `EPOLLOUT`；此后 15 次 `send` 看到 `isWriting()` 直接入队不调 `::write`，而每次 `handleWrite()` 都是在 `epoll_wait` 确认 socket 可写后才调用 `::write`，因此每次都能写出部分字节而非返回 `EWOULDBLOCK`。
3. **`highWaterMarkCallback_` 和 `writeCompleteCallback_` 为什么通常成对使用？**
   **答案**：前者在缓冲区越过上限时通知上游“踩刹车（暂停发包/限流）”，后者在积压全部写入内核清空时通知上游“松刹车（恢复发包）”；缺了后者，限流后就无法自动恢复吞吐。

</details>

## 10. 模式卡片

| 模式 | 解决什么问题 | 代价与限制 | 不适用场景 |
|---|---|---|---|
| 空队列直写 + 有积压入队 | 正常链路低延迟，拥堵链路严格保序 | 同连接的所有发送必须在所属 I/O 线程串行执行 | UDP 等无连接/允许乱序或丢弃的数据报场景 |
| 按需开关 `EPOLLOUT` | 避免 LT 模式下无数据可写时忙轮询 | 每次进入/退出积压状态需调用 `epoll_ctl` | 业务层自己控制 `ET` 状态机的极简单写循环 |
| 上升沿高水位 + `writeComplete` | 让发送速度自动匹配慢读端，把缓冲峰值压在常数级 | 需要生产者配合暂停/恢复，无法配合的恶意连接仍需硬上限强杀 | 实时音视频等“宁可丢老帧也不能阻塞/缓存”的场景（应直接丢弃而非排队） |

## 11. 下次预习

- **阅读**：Day 12 · 跨线程投递、`eventfd` 与定时器（[Week 02 导读](../00-primer.md#按七个问题读源码) · [任务投递 `EventLoop.cc#L148`](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/EventLoop.cc#L148) · [TimerQueue](https://github.com/chenshuo/muduo/blob/v2.0.2/muduo/net/TimerQueue.cc#L116)）。
- **带着问题**：业务线程调用 `conn->send()` 时并不在连接所属的 I/O 线程，如果 I/O 线程此时正阻塞在 `epoll_wait` 上，`queueInLoop` 是怎样用 `eventfd` 把它立刻叫醒的？如果某个回调阻塞了很久，挂在同一个 loop 上的定时器会发生什么？
