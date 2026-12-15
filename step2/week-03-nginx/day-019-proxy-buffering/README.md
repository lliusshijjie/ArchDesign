---
day: "19"
week: 3
delivered_on: "2026-12-15"
title: "缓冲、临时文件与慢客户端"
tool: "NGINX release-1.28.0"
source:
  - "src/event/ngx_event_pipe.h: ngx_event_pipe_t, ngx_event_pipe_input_filter_pt, ngx_event_pipe_output_filter_pt"
  - "src/event/ngx_event_pipe.c: ngx_event_pipe, ngx_event_pipe_read_upstream, ngx_event_pipe_write_to_downstream, ngx_event_pipe_write_chain_to_temp_file"
  - "src/http/ngx_http_upstream.c: ngx_http_upstream_send_response, ngx_http_upstream_process_upstream"
patterns:
  - "把上下游速率失配问题转成有界内存队列 + 懒创建磁盘临时文件的统一 FIFO 管道"
  - "先泄洪下游写队列再拉上游，用 EAGAIN 驱动只按需开启 EPOLLOUT 避免空转"
  - "开启临时文件溢写以早释放宝贵的后端 Worker；关闭临时文件则摘除上游 EPOLLIN 反压后端"
  - "磁盘有未读数据时预留一格暂存缓冲，防止内存峰值突破配置上限或出现溢写-回读死锁"
prerequisites:
  - "Week 03 导读"
  - "Day 11 非阻塞发送、写缓冲与背压"
  - "Day 18 Upstream 连接和代理状态机"
estimated_minutes: 105
primary_language: "C++20"
environment: "Linux / WSL2"
---

# Day 19 · 缓冲、临时文件与慢客户端

> 后端上游吐出 256 KiB 响应只需 1 毫秒，但一个走弱网的慢客户端可能要用几百毫秒甚至几十秒才能读完：如果无限在内存里囤积响应体，几个并发慢客户端就能把 Worker 拖至 OOM；如果死卡内存上限又不准落盘，上游后端就会被背压拖死在慢连接上；NGINX 的 `ngx_event_pipe` 用**有界内存缓冲 + 按需临时文件溢写 + 反压摘除上游可读事件**在三者之间划出了清晰可控的边界。

## 0. 工程问题与运行前预测

反向代理作为中间人连接了“局域网高带宽的后端微服务”与“公网带宽抖动剧烈的终端客户”，缓冲策略一旦设计失衡，线上立刻暴出三类故障：

1. **无上限内存队列拖垮整机 RSS**：每次从后端 `recv()` 成功就往 `std::deque` 追加数据，100 个慢下载客户端就能在 Worker 内存里堆积数 GB 响应体直到 OOM Kill；
2. **禁止落盘却没停读上游 / 或允许落盘却破坏字节顺序**：当内存到达上限后若既停不住后端读，或者把后到的区块落盘却又抢先把内存尾端的新区块发给客户端，下载文件直接出现字节错位甚至哈希损坏；
3. **写完之前永远开启 `EPOLLOUT` 空转 + 请求结束漏删临时文件**：`epoll_wait` 在没有待发数据时疯狂水平触发，同时 `/tmp` 在几次发布后被遗忘的溢出文件塞满磁盘。

今天固定 **256 KiB** 上游响应数据与 FNV-1a 64 位校验和，**改变下游读取速度和缓冲上限**，回答四个核心问题：

1. 当下游快速读取时，缓冲管道是否能做到全程不碰磁盘（零临时文件）并把峰值内存压在设定上限以内？
2. 当下游刻意放慢（初始停顿 + 每 8 KiB 休眠）、内存缓冲又被锁死在 16 KiB 时，代理如何把超过内存配额的数据安全溢写进 `/tmp` 临时文件，同时让后端上游在 1–2ms 内早早读完退出？
3. 在磁盘有未读旧字节、内存又有刚读入新字节的交替过程里，怎么保证**严格 FIFO 字节顺序**，且峰值内存绝不超过 16 KiB 上限？
4. 若把 `max_temp_file_size` 设为 `0`（禁用临时文件），同一批慢下游会怎样把背压顺着 `EventPipe` 反传到上游，让上游可读事件反复暂停（`up_pauses > 0`）并拖慢上游退出时刻？

### 运行前预测

- **预测 1（快客户端零落盘）**：在下游无停顿、RAM 上限 32 KiB 条件下，`temp_created=0`、`temp_written=0`、`up_pauses=0`，`up_ms` 与 `down_ms` 都在个位数毫秒同步完成。
- **预测 2（慢客户端 + 开启临时文件：早放后端）**：下游触发 `EAGAIN` 后，16 KiB RAM 迅速占满，旧数据从 `mem_queue_` 头部按 FIFO 溢写进 `/tmp/day019-spill-*`；上游不被阻塞（`up_pauses=0`）并在数毫秒内率先结束，而下游慢悠悠从磁盘+内存按序读完 262,144 字节（哈希精确相等），完成后临时文件被自动关闭并 `unlink`。
- **预测 3（慢客户端 + 禁用临时文件：反压后端）**：设 `max_temp_file_size = 0` 后，`temp_created=0`、`temp_written=0`，一旦 RAM 逼近 16 KiB，`EventPipe` 摘除 `upstream_fd` 的 `EPOLLIN`（`up_pauses > 0`），直至下游腾出空间才恢复监听；此时 `upstream_done_ms` 被拉长到与慢下游接近，但全局内存峰值依旧严格锁在 `<= 16384` 字节。

## 1. 架构设计：内存队列 + 临时文件的严格 FIFO 流水线

`PipeRunner` 在单条 `epoll` 主循环中始终优先调度“写下游腾空间 -> 读上游防溢出 -> 按需启停 `EPOLLOUT`/`EPOLLIN`”：

```mermaid
flowchart TD
    D[下游 socket 可写 EPOLLOUT] --> W[writeToDownstream 优先泄洪]
    W --> L1{in_flight_out_ 非空?}
    L1 -->|是| S[send 给下游，发完清空间]
    L1 -->|否| L2{temp_file 有未读字节?}
    L2 -->|是| R1[pread 到 staging 缓冲发送]
    L2 -->|否| R2[从 mem_queue_ 头部弹出下一块发送]

    U[上游 socket 可读 EPOLLIN] --> B{"mem_queue_ + buf_size > 允许上限?"}
    B -->|未超限| RC[recv 并追加到 mem_queue_ 尾部]
    B -->|超限| T{"max_temp_file_size > 0 且磁盘未满?"}
    T -->|是| SP[将 mem_queue_.front 按序 pwrite 进 temp_file 尾部]
    SP --> B
    T -->|否| P[摘除 upstream_fd EPOLLIN，记录一次反压暂停]
```

关键资源与顺序不变量的维护边界：

| 组件 / 状态 | 数据角色与流向定位 | 修改时机 | 核心不变量 |
|---|---|---|---|
| `in_flight_out_` | 最老的待发送字节窗口 | 优先续写至 `in_flight_off_ == size()` 后清空 | 在所有未发字节中永远处于最前端，任何时候先发送完它 |
| `TempSpillFile`（`/tmp/day019-spill-*`） | 溢出的**中段老字节** | 仅首次溢写时 `mkstemp` 懒创建，从 `mem_queue_.front()` 尾追加 `pwrite` | 比 `mem_queue_` 现存块更老、比 `in_flight_out_` 更新；析构时强制 `close + unlink` |
| `mem_queue_` | 最新从上游读入的内存块双端队列 | 从 `upstream_fd_` 读入尾插；向下游发送或向磁盘溢写均只从头部弹出 | `mem_queue_bytes_ + in_flight_out_.size() <= max_mem_bytes_` 恒成立；磁盘有未读数据时额外给 `in_flight` 预留 `buf_size` 避免死锁 |
| `upstream_paused_` / `downstream_want_write_` | `epoll` 事件开关与背压阀门 | RAM 满且无法落盘时摘除上游 `EPOLLIN`；队列或磁盘非空时挂上下游 `EPOLLOUT` | 下游无待发数据时绝不挂 `EPOLLOUT` 防 CPU 空转；上下游空间腾出后立刻恢复 `EPOLLIN` |

## 2. 上游 NGINX 源码走读（`release-1.28.0`）

对应关系集中于以下两个上游核心文件（及 `http_upstream` 入口）：

1. **Event Pipe 核心机制与头文件**：[`src/event/ngx_event_pipe.h`](https://github.com/nginx/nginx/blob/release-1.28.0/src/event/ngx_event_pipe.h) 与 [`src/event/ngx_event_pipe.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/event/ngx_event_pipe.c)
   - `ngx_event_pipe_t` 定义了核心缓冲链表：`in`（待输出到下游的缓冲链）、`out`（刚从临时文件预读或待写的链）、`busy`（已交给过滤器链但尚未写完的缓冲区）和 `free_raw_bufs`（可复用的内存池空闲块），通过 `bufs.num` 和 `bufs.size`（对应 `proxy_buffers`）以及 `busy_size`（`proxy_busy_buffers_size`）限制进程态内存天花板。
   - `ngx_event_pipe(ngx_event_pipe_t *p, ngx_int_t do_write)` 采用与本实验完全一致的对称循环：只要 `do_write` 为真，先调 `ngx_event_pipe_write_to_downstream()` 把下游积压写出去并释放内存块到 `free_raw_bufs`，接着再调 `ngx_event_pipe_read_upstream()` 接收新字节。
   - 当下游卡在 `NGX_AGAIN`（`downstream->write->ready == 0`）且所有 `allocated` 内存块耗尽时：`ngx_event_pipe_read_upstream()` 会尝试调 `ngx_event_pipe_write_chain_to_temp_file()` 把已经收满的缓冲链落入 `p->temp_file` 腾出空闲内存；若配置禁用临时文件或达到 `max_temp_file_size`，上游不再分配新内存，只等待下游释放（设置 `upstream_blocked` 并通过反压暂停继续读上游）。
2. **HTTP 代理与 `proxy_buffering` 配置接管**：[`src/http/ngx_http_upstream.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_upstream.c)
   - `ngx_http_upstream_send_response()` 判断是否开启 `u->buffering`（默认开启，可通过 `proxy_buffering off` 或响应头 `X-Accel-Buffering: no` 动态关闭）：开启缓冲时构建 `ngx_event_pipe_t` 并挂上 `ngx_http_upstream_process_upstream()` 处理读事件；关闭缓冲时则退化为单缓冲区透传模式（`ngx_http_upstream_process_non_buffered_upstream()`），读到多少写多少并直接依赖下游背压卡住上游速率。

### 同步核对上游符号的检索命令

```bash
rg -n "ngx_event_pipe\(|ngx_event_pipe_read_upstream|ngx_event_pipe_write_to_downstream|ngx_event_pipe_write_chain_to_temp_file" \
  src/event/ngx_event_pipe.c
rg -n "ngx_http_upstream_send_response|ngx_http_upstream_process_upstream|proxy_max_temp_file_size" \
  src/http/ngx_http_upstream.c
```

### 可迁移的 5 项工程手法

1. **“先排下游、再拉上游”的事件调度顺序**：只要下游可写，优先发送存量、归还缓冲块，能极大概率避开不必要的磁盘溢写。
2. **用 `EPOLLIN` 摘除/恢复做无锁跨边界背压**：单线程内无需条件变量或自旋锁，靠操作红黑树上事件掩码就能零成本告诉内核暂停接收远端 TCP/Unix 流，进而依靠 TCP 滑动窗口自动反压对端发送速率。
3. **懒创建 + RAII 清场保证正常路径零磁盘 I/O**：99% 健康客户端根本不触发 `mkstemp`/`open`，只有真遇到持续慢客户端才会开出临时文件，且路径绑定句柄生命周期防止漏盘。
4. **预留 1 个回读 staging 槽位杜绝有限配额死锁**：当同时支持“有限内存”和“有限临时文件”时，绝对不能允许 `mem_queue` 把 100% 内存吃完后再去分配 `readNext` 的读取内存，必须提前留出一个块配额（`max_mem_bytes - buf_size`）。
5. **只在需要写时订阅 `EPOLLOUT`**：数据彻底发空后立刻用 `EPOLL_CTL_MOD` 退订 `EPOLLOUT`，是水平触发 `epoll` 下避免 CPU 100% 空转的铁律。

### 不适用边界（反例）

- **Server-Sent Events (SSE) / LLM 逐 Token 流式输出**：若流式响应每次只输出几个字节或依赖实时首字节刷新，大块缓冲甚至等待凑满缓冲再发会让前端卡顿几秒钟才突然吐出整段；这类接口必须关闭缓冲（`proxy_buffering off` / `X-Accel-Buffering: no`）配合 `flush`。
- **本地 SSD/IOPS 极度敏感的高吞吐媒体代理**：把大量慢视频下载溢写到容器本地盘可能打满磁盘 IOPS 并反噬同宿主机上的数据库进程；这类服务更适合适当限制 `proxy_max_temp_file_size 0` 让背压由更上层负载均衡或客户端限速承担。

## 3. 故障定位表与 PR 评审练习

### 第一断点定位表

| 故障现象 | 第一断点检查点 | 常见根因 | 修复方向 |
|---|---|---|---|
| 开启临时文件后，慢客户端下载到的压缩包总是校验失败（哈希不匹配） | `PipeRunner::trySpillOneFrontChunk()` 与 `loadNextOutChunk()` | 把新收到的块从 `mem_queue_` 尾部溢写到磁盘，或者先读 `mem_queue_` 再读 `temp_file_`，导致前段和后段字节倒挂 | 必须只从 `mem_queue_.front()` 弹出溢写到 `temp_file_` 尾部，输出时严格 `in_flight -> temp_file -> mem_queue` |
| 关闭临时文件后，遇到慢客户端代理反而挂死停滞，甚至最后 `epoll_wait` 超时 | `PipeRunner::maybeResumeUpstream()` | 只挂起了 `upstream_paused_ = true`，在 `writeToDownstream()` 排出空间后忘记重新 `EPOLL_CTL_MOD` 挂回 `EPOLLIN` | 每次写循环尝试或 `epoll` 尾声调 `maybeResumeUpstream()` 检查配额重开 `EPOLLIN` |
| 传输空闲或慢下载在等待上游，单核 CPU 瞬间飙升到 100% | `PipeRunner::syncDownstreamWriteInterest()` | 初始化直接给 `downstream_fd_` 一直挂上 `EPOLLOUT`，即使没有待写数据也每轮立刻返回就绪 | 动态比对 `want_write` 状态变化，仅在队列/磁盘有待发字节时注册 `EPOLLOUT` |
| 在限定小临时文件上限的场景下偶发内存超标或卡死 | `PipeRunner::canReadMoreUpstream()` | 在磁盘仍有未读字节时仍允许 `mem_queue` 吃满 `max_mem_bytes_`，回读磁盘时再申缓冲区就突破了上限 | 当 `spill_file_.unreadBytes() > 0` 时预留 `buf_size` 给 `in_flight_out_` |

### PR 变更评审练习

假设同事在重构 `PipeRunner::loadNextOutChunk()` 时，为了“避免磁盘 `pread` 拖慢内存里已有数据的发送”，写了下面这段“优化”代码：

```cpp
bool PipeRunner::loadNextOutChunk() {
    if (!in_flight_out_.empty()) {
        return true;
    }
    if (!mem_queue_.empty()) {
        in_flight_out_ = std::move(mem_queue_.front());
        mem_queue_bytes_ -= in_flight_out_.size();
        mem_queue_.pop_front();
        return true;
    }
    if (spill_file_.unreadBytes() > 0) {
        // 先发内存，等内存空了再发临时文件
        ...
    }
    return false;
}
```

请指出这段优化为什么是一场灾难：
- **评审结论（Must Request Changes）**：一旦 `mem_queue_` 先前触发了溢出，**先进入系统的数据位于 `spill_file_`，后进入的数据留在 `mem_queue_` 尾部**。若优先发 `mem_queue_`，后到的数据会插队到早该先发的旧数据前面写给客户端（如果上游还在不断吐新数据，旧数据还会被无限饿死），在 HTTP 流上表现为**文件正文字节乱序损坏**，本实验的 FNV-1a 校验会在几毫秒内直接报错失败。

## 4. C++20 实验与实时验证

实验源码位于 [code/](code/)，零第三方库依赖：

- [CMakeLists.txt](code/CMakeLists.txt)：Linux 平台检查、链接 `Threads::Threads` 并配置 3 组 CTest 用例；
- [temp_spill_file.hpp](code/temp_spill_file.hpp) / [temp_spill_file.cpp](code/temp_spill_file.cpp)：按需懒创建 `/tmp/day019-spill-*` 临时文件、`pwrite`/`pread` 双游标读写及析构 `close + unlink` 清理；
- [event_pipe.hpp](code/event_pipe.hpp) / [event_pipe.cpp](code/event_pipe.cpp)：非阻塞 `epoll` 双端缓冲管道，统一控制 RAM 天花板、FIFO 临时文件溢写、有界预留回读、摘除 `EPOLLIN` 背压以及按需开关 `EPOLLOUT`；
- [buffering_scenarios.hpp](code/buffering_scenarios.hpp) / [buffering_scenarios.cpp](code/buffering_scenarios.cpp) / [main.cpp](code/main.cpp)：固定 256 KiB 确定性载荷 + FNV-1a 64 位端到端校验，对照三组读速与缓冲配置。

### 在 Linux 或 WSL2 构建并运行测试

```bash
(
  set -euo pipefail
  build=$(mktemp -d /tmp/day019-build-XXXXXX)
  trap 'rm -rf -- "$build"' EXIT
  cmake -S step2/week-03-nginx/day-019-proxy-buffering/code -B "$build"
  cmake --build "$build" --parallel 4
  (cd "$build" && ctest --output-on-failure -V)
)
```

### 实测输出（WSL2 Ubuntu 20.04 / Linux 6.6.87 / GCC 9.4.0 / CMake 3.16.3）

在 WSL2 Ubuntu 20.04（`g++ 9.4.0`、`cmake 3.16.3`、`-Wall -Wextra`）下零警告编过并运行全部 3 项 CTest，实测输出如下：

```text
1: === Scenario 1: fast_downstream_in_memory ===
1: [fast in-memory] ok=1 bytes=262144 peak_mem=16128 temp_written=0 temp_created=0 up_pauses=0 up_ms=1 down_ms=1
1: PASS: Scenario 1 verified fast downstream transfers zero disk spill within RAM cap.
1/3 Test #1: day019_fast_downstream_in_memory ..............   Passed    0.01 sec

2: === Scenario 2: slow_downstream_temp_spill ===
2: [slow temp-spill] ok=1 bytes=262144 peak_mem=16256 temp_written=241920 temp_unlinked=1 down_eagain=90 up_pauses=0 up_ms=1 down_ms=169
2: PASS: Scenario 2 verified bounded RAM, FIFO temp spill, early upstream close, and cleanup.
2/3 Test #2: day019_slow_downstream_temp_spill .............   Passed    0.17 sec

3: === Scenario 3: slow_downstream_no_temp_backpressure ===
3: [slow no-temp backpressure] ok=1 bytes=262144 peak_mem=16128 temp_written=0 down_eagain=74 up_pauses=29 up_ms=121 down_ms=129
3: PASS: Scenario 3 verified backpressure pauses upstream EPOLLIN under strict RAM cap without disk.
3/3 Test #3: day019_slow_downstream_no_temp_backpressure ...   Passed    0.13 sec

100% tests passed, 0 tests failed out of 3
```

对照运行结果与运行前预测（三组完全同一份 `262,144` 字节载荷且 FNV-1a 校验全部匹配）：
- **Scenario 1（快读无落盘）**：下游与上游均在 `1ms` 结束，`peak_mem=16128 <= 32768`，`temp_created=0`、`up_pauses=0`。
- **Scenario 2（慢读开启落盘）**：面对 `90` 次下游 `EAGAIN`，RAM 严格守在 `16256 <= 16384`；`241,920` 字节被按序溢写进临时文件并在结束后自动清理（`temp_unlinked=1`）；最重要的是**上游 `up_ms=1` 即全部读完释放后端**，而下游在 `169ms` 才慢速吸收完毕。
- **Scenario 3（慢读禁用落盘）**：同样 `16384` 内存天花板（实测 `peak_mem=16128`）、同样遇到 `74` 次下游 `EAGAIN` 且禁止落盘（`temp_written=0`）时，背压把上游 `EPOLLIN` 暂停了 `29` 次，上游被迫陪着慢客户端一直拖到 `121ms` 才写完收尾。

*(注：本实验已完整验证于 WSL2 Linux x86_64 环境，未在原生 macOS `kqueue` 或 Windows 下编译运行。)*

## 5. 迁移检查表

- **接口与生命周期**：内存队列与磁盘临时文件之间是否建立了严格的 FIFO 次序与有界内存配额？请求任何异常或超时结束时，临时文件是否无条件执行了 `close + unlink`？
- **测试覆盖**：是否固定同一份带校验和的载荷，分别验证了“快读零磁盘”、“慢读溢出释放上游”与“禁磁盘时暂停上游拉取（背压）”三组指标对比？
- **可观测性**：指标能否区分 `peak_mem_bytes`、`temp_bytes_written`、`downstream_eagain_count`、`upstream_read_pauses` 以及上下游各自的耗时分位 (`up_ms` vs `down_ms`)？

## 6. 练习与自测

- **基础题**：把 Scenario 2 中的 `max_mem_buffers` 从 `4`（16 KiB）分别调大到 `16`（64 KiB）和 `64`（256 KiB）并重跑测试，观察 `temp_bytes_written` 的下降幅度，直到 `64` 缓冲（等于整个响应长度）时验证临时文件重新归零。
- **进阶题**：在 `EventPipe` 中加入一个“有限磁盘配额后退化为反压”的组合场景：保持 `max_mem_buffers = 4`（16 KiB），把 `max_temp_file_size` 设为 `64 KiB`（65536 字节），验证 256 KiB 慢下载如何先溢写满 64 KiB 磁盘、紧接着自动触发 `upstream_read_pauses > 0` 把剩下的 176 KiB 靠 `EPOLLIN` 背压平滑传递完毕（同时校验和与内存峰值依然不超标）。
- **挑战题**：参考 NGINX `proxy_buffering off` 路径，给 `PipeConfig` 增加 `bool buffering = false` 模式：去掉 `mem_queue_` 多块囤积与 `TempSpillFile`，只保留单一 `buf_size` 搬运槽位，对比相同慢下游下对每个字节端到端交付延迟与上游阻塞程度的变化。

<details>
<summary>自测题与答案（点击展开）</summary>

1. **为什么同样服务慢客户端，`max_temp_file_size = 512 KiB` 能让 `up_ms=1` 就释放后端，而 `max_temp_file_size = 0` 会把 `up_ms` 拖到 `121ms`？生产架构上各适用什么场景？**
   > 当允许临时文件落盘时，代理用自己的廉价本地磁盘缓冲替昂贵的上游应用 Worker（比如 Python/PHP/JVM 进程、或占着数据库连接池的微服务）迅速接下了全部 256 KiB 响应，上游后端 1ms 就能立刻归还线程池服务下个用户；而禁用临时文件时，代理必须关闭 `EPOLLIN` 反压上游，把慢客户耗时“透传”给上游保持住它的连接和内存。常规 Web 后端保护应开启适量缓冲与合理临时文件上限；只有对实时流式推送或磁盘完全不可写的无状态边缘节点才关闭缓冲。
2. **本实验里如果在 `epoll` 事件循环中先调 `readFromUpstream()` 再调 `writeToDownstream()`，在临界配额附近会发生什么？**
   > 每轮都要等到下游先排空至少一帧腾出空间，才能拉上游。如果一上来 `upstream` 和 `downstream` 同时就绪而内存刚好踩在边界上，先拉上游会提前多触发一次不必要的溢写或 `upstream_paused` 切换，然后才发现下游原本能立刻写出 4 KiB 腾空槽位。先排下游再拉上游是降低抖动和减少不必要磁盘读写的经典顺序。
3. **为什么不直接把刚来的数据直接追加到 `TempSpillFile`，而一定要从 `mem_queue_.front()` 拿最老的数据去落盘？**
   > 为了保住单一顺序流。假定 `in_flight_out_` 之外已经存在未送达内存队列 `mem_queue_ = [C1, C2, C3, C4]`，此时 `C5` 刚到达：若把 `C5` 落盘，随后当更多块也落盘时，你就得记录到底是哪些片在内存、哪些片在磁盘才能交错拼回顺序；而永远把**队列头部最老块 `[C1]`** 往 `temp_file_` 尾部倒出，就能恒定保持“已切分出来的最老连续前段在磁盘，最新连续尾段在内存”，无论发生多少次溢写和发送，字节永远单调不乱序。

</details>

## 7. 模式卡片与下节预告

- **模式名称**：Bounded Memory Queue with FIFO Disk Spill & Backpressure Valve（带按序磁盘溢写与背压阀门的有界缓冲管道）
- **核心不变量**：`in_flight_out_ -> TempSpillFile -> mem_queue_` 严格单调保序；全局内存占用死守配额上限；磁盘可用时吸纳慢客户端保护上游，磁盘关闭/满额时摘除 `EPOLLIN` 传递背压。
- **下节预告 · Day 20**：[响应过滤器链](../../ROADMAP.md#w3--nginx)——数据有了缓冲与出口后，进入响应写回前端的最后一公里，比较 Header Filter 与 Body Filter 两条逆序/顺序链表在改写响应头（`Content-Length` vs 分块）和切分流式数据块上的协同规则。
