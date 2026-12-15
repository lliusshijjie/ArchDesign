---
day: "21"
week: 3
delivered_on: "2026-12-15"
title: "周复盘：可重载反向代理"
tool: "NGINX release-1.28.0"
source:
  - "src/os/unix/ngx_process_cycle.c: ngx_master_process_cycle, ngx_start_worker_processes, ngx_signal_worker_processes, ngx_worker_process_cycle"
  - "src/http/ngx_http_core_module.c: ngx_http_core_run_phases"
  - "src/core/ngx_palloc.c: ngx_pool_cleanup_add, ngx_destroy_pool"
  - "src/http/ngx_http_upstream.c: ngx_http_upstream_init_request, ngx_http_upstream_connect, ngx_http_upstream_send_response"
  - "src/event/ngx_event_pipe.c: ngx_event_pipe, ngx_event_pipe_write_chain_to_temp_file"
  - "src/http/ngx_http_header_filter_module.c: ngx_http_header_filter"
patterns:
  - "用双代共享监听热重载 + 配置预校验保护在线慢连接，让新请求直达新一代 Worker"
  - "把 ACCESS 鉴权、Upstream 状态机、有界内存/临时文件缓冲和响应头注入装进同一连接生命周期"
  - "单条连接退场或进程超时强杀时，连带关闭上下游 FD 并 unlink 临时溢写文件"
  - "以 worker_shutdown_timeout 切断无限等待的僵死下游，守住多代并行时的内存与句柄预算"
prerequisites:
  - "Day 15 Master、worker 与配置重载"
  - "Day 16 HTTP phase 与请求恢复"
  - "Day 17 请求内存池与清理"
  - "Day 18 Upstream 连接和代理状态机"
  - "Day 19 缓冲、临时文件与慢客户端"
  - "Day 20 响应过滤器链"
estimated_minutes: 120
primary_language: "C++20"
environment: "Linux / WSL2"
---

# Day 21 · 周复盘：可重载反向代理

> 本周六篇单元拆开了 NGINX 在长寿命生产环境运行所需的六根支柱：控制面的多代共享监听热切换（Day 15）、单进程非阻塞的 phase 调度（Day 16）、短生命周期连接绑定的资源清理（Day 17）、划分头前/头后不可逆边界的 Upstream 状态机（Day 18）、控制慢客户端内存天花板的有界缓冲与磁盘溢写（Day 19）以及有序响应过滤器（Day 20）。今天把这六块拼图焊进同一个可编译、可注入故障、可多进程联调的 C++20 反向代理实验室，验证“新请求、慢下载、坏配置与僵死连接”的完整交界。

## 0. Week 03 全景问题与运行前预测

把单独看懂的 6 个组件拼回一台持续在线的反向代理后，所有子系统之间的耦合风险都会浮出水面：

1. **热重载遇上慢速大响应 + 临时文件清理**：`gen=1` 正在通过有界 RAM + `/tmp/day021-spill-*` 慢速转发 512 KiB 给客户端时运维执行 reload；若老 Worker 被提前杀掉，下载断流且 `/tmp` 临时文件永久遗留；若老 Worker 没第一时间关闭 `listen_fd`，新请求还会钻进旧配置（带旧 `X-Filter-Tag`）；
2. **错误配置 & 后端宕机组合击穿**：配置文件有误时，不能波及 `gen=1`；配置格式正确但后端端口已经关闭时，`gen=2` 的非阻塞 `connect()` 必须精准返回 `502 Bad Gateway` 而不能卡死 Worker；
3. **无磁盘溢写模式 + 卡死慢客户端跨越 Reload**：关闭临时文件（`max_temp_file_size = 0`）走纯内存背压时，一个读完响应头就停止接收的慢客户端会让上游背压驻留；若没有 `worker_shutdown_timeout_ms` 收口，`gen=1` 就会永远滞留不退。

围绕本周复盘验收问题——**注入错误配置和慢客户端，验证旧连接与新请求的边界**，设定三组运行前预测：

- **预测 1（512 KiB 慢下载跨越 Reload + 双代隔离 + 鉴权与头过滤）**：慢客户端带上合法 Token 请求 `/large`，拿到 `gen=1` 注入的 `X-Proxy-Gen: 1` 与 `X-Filter-Tag: tag-v1` 响应头后在半途暂停读取；触发重载至 `v2` 后，`gen=1` 与 `gen=2` 同时存活（`gen1_alive=1, gen2_alive=1`）。新进 `/fast` 请求由 `gen=2` 响应且带 `X-Filter-Tag: tag-v2`，携带错误 Token 则被 `gen=2` 的 `ACCESS` 守门直接拒绝 `403 Forbidden`。慢客户端恢复读取后从 `gen=1` 收齐全部 524,288 字节且 FNV-1a 校验完全匹配，`gen=1` 随后干净退出被 Master 回收，`SPILL_LEFT=0`。
- **预测 2（坏配置回滚与 502 故障隔离）**：对正在服务的 `gen=1` 注入 `worker_processes=0` 非法配置，`reload()` 在 `fork` 前拦截报错，`gen=1` 原 PID 不变；再切至指向已关闭端口的合法配置，新代 `gen=2` 稳定处理并返回带 `X-Proxy-Gen: 2` 的 `502 Bad Gateway`。
- **预测 3（纯内存背压下的卡死客户端超时收口）**：以 `worker_shutdown_timeout_ms=150` 与 `max_temp_file_size=0` 启动 `gen=1`，卡死客户端拿到头部后彻底停读；重载到 `v2` 后 `gen=2` 正常服务 `/fast`，而 `gen=1` 在 150ms 到期后主动撕毁卡死连接并退出（`received_bytes < 524288` 且观测到截断 `EOF`）。

## 1. 周复盘架构映射：六课拼图怎样在一条连接里咬合

```mermaid
flowchart TD
    M[ProxyMaster<br/>Day 15: 校验配置 / 共享 listen_fd / 双代 CMD_QUIT] -->|fork + socketpair| W1[ProxyWorker Gen1<br/>CMD_QUIT 后关 listen_fd 并排空旧连接]
    M -->|fork + ready_pipe 'R'| W2[ProxyWorker Gen2<br/>立即接管全量新连接]

    subgraph 单 Worker 连接全生命周期["ProxySessionOps · 单连接流水线"]
        C1[1. ReadClientReq + ACCESS 守门<br/>Day 16: Token 不匹配直返 403] --> C2[2. Non-Blocking Upstream Connect<br/>Day 18: SO_ERROR 失败直返 502]
        C2 --> C3[3. Header Filter 注入<br/>Day 20: 写 X-Proxy-Gen / X-Filter-Tag]
        C3 --> C4[4. Bounded Pipe + Spill / Backpressure<br/>Day 19: RAM 16KiB 上限 + FIFO /tmp 溢写]
        C4 --> C5[5. Scoped Cleanup 退场<br/>Day 17: 关双端 FD + unlink 临时文件]
    end

    W1 --> 单 Worker 连接全生命周期
    W2 --> 单 Worker 连接全生命周期
```

Week 03 各日机制在本实验中的具体落点对照：

| 周专题 | 本周核心模型 | 在可重载反代实验中的对应实现 |
|---|---|---|
| Day 15 · Master/Worker | 配置前置校验、共享 `listen_fd`、`ready` 握手、`CMD_QUIT` 摘除监听、世代回收 | `ProxyConfigStore` + `ProxyMaster` + `ProxyWorker` 控制通道与 `waitpid` |
| Day 16 · HTTP Phase | `ACCESS` 阶段前置拦截与直接终结，避免无权限流量穿透上游 | `handleClientFd` 读取 `\r\n\r\n` 后核对 `X-Auth-Token`，不匹配立刻 `startDirectError(403)` |
| Day 17 · 池与资源清理 | 短生命周期连接的所有 OS 资源绑定在同一归属域，任何路径退场全清 | `removeConn()` 与 `LazySpillFile::~LazySpillFile()` 成对关闭上下游 FD 并 `unlink` 溢写文件 |
| Day 18 · Upstream 代理 | 非阻塞建连 + `SO_ERROR` 校验 + `header_sent` 后禁重试收口 | `startUpstreamConnect` / `handleUpstreamFd` 对关闭端口收口 `502`，头发出后断流只截断 |
| Day 19 · 缓冲与溢写 | 有界内存上限 + 按序 `/tmp` 溢写 + 禁磁盘时摘 `EPOLLIN` 反压 | `ProxySessionOps::canBufferMoreUpstream`、`spillOldestBodyChunk` 与 `drainToClient` |
| Day 20 · 响应过滤器链 | 响应发往客户端前注入/改写头部元数据 | `readUpstreamData` 在头部尾注入 `X-Proxy-Gen`、`X-Config-Version`、`X-Worker-Pid`、`X-Filter-Tag` |

## 2. 上游 NGINX 全局视角核对（`release-1.28.0`）

整周复盘涉及的 NGINX 核心源码链路：

- **控制面入口**：[`src/os/unix/ngx_process_cycle.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/os/unix/ngx_process_cycle.c)（Master 先建新 `cycle` -> 起新代 -> 令旧代 `ngx_close_listening_sockets` 排空）
- **HTTP 请求与 Phase**：[`src/http/ngx_http_core_module.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_core_module.c) 与 [`src/http/ngx_http_request.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_request.c)
- **请求池与清理**：[`src/core/ngx_palloc.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/core/ngx_palloc.c)
- **代理与双端缓冲**：[`src/http/ngx_http_upstream.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_upstream.c) 与 [`src/event/ngx_event_pipe.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/event/ngx_event_pipe.c)
- **头序列化与写出**：[`src/http/ngx_http_header_filter_module.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_header_filter_module.c) 与 [`src/http/ngx_http_write_filter_module.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_write_filter_module.c)

### 串联检索整周关键路径

```bash
rg -n "ngx_master_process_cycle|ngx_worker_process_cycle" src/os/unix/ngx_process_cycle.c
rg -n "ngx_http_core_run_phases|ngx_http_finalize_request" src/http/
rg -n "ngx_destroy_pool|ngx_event_pipe|ngx_http_upstream_send_response|ngx_http_top_header_filter" src/
```

## 3. 周复盘故障定位表与 PR 评审要点

| 跨模块症状 | 涉及课程交叉点 | 根因排查焦点 | 修复准则 |
|---|---|---|---|
| 半闭（`SHUT_WR`）客户端发起 `/large` 后立刻断连失败 | Day 13/16/21 (`epoll` 半关闭) | `handleClientFd` 误把 `EPOLLRDHUP`（对端只关了写端）当成全连接出错直接 `removeConn` | 读完请求头进入传输期后，仅响应 `EPOLLERR \| EPOLLHUP` 异常，允许合法 `SHUT_WR` |
| 禁磁盘模式下 `gen=1` 被慢客户端钉死，同时 `gen=2` 的健康请求也被连坐卡住 | Day 18/19/21（Mock 后端与多连接 `poll`） | 后端服务器或单进程循环里存在按条同步阻塞发送循环，背压住条 A 就堵死条 B | 无论是代理还是测试后端，所有多连接 I/O 必须全部用非阻塞状态机分片推进 |
| 触发 `worker_shutdown_timeout` 强退后 `/tmp` 里遗留大量碎片文件 | Day 15/17/19（强制强退 vs 资源钩子） | Worker 超时跳出主循环只调了 `::_exit(0)` 没清理连接对象或忘调 `spill.cleanup()` | 必须在退出前遍历销毁所有 `ProxyConn` 或保证所有 FD/文件通过显式清理关闭并 `unlink` |
| Slow 客户端设置小 `SO_RCVBUF` 却仍瞬间收完 128 KiB 没跨过 reload | Linux TCP 窗口初始化时机 | 在 `::connect()` 之后才 `setsockopt(SO_RCVBUF)` 没限制初始 SYN 接收窗口，加上循环回环 `tcp_wmem` 过大 | 必须在 `connect()` 前设置 `SO_RCVBUF`，服务端 `accept` 后同步限制 `SO_SNDBUF` |

## 4. C++20 综合实验与实测验证

实验源码位于 [code/](code/)，全部单文件均严格保持模块化拆分且无任何第三方库依赖：

- [CMakeLists.txt](code/CMakeLists.txt)：Linux 平台检查、`Threads::Threads` 链接及 3 组端到端 CTest；
- [proxy_config.hpp](code/proxy_config.hpp) / [proxy_config.cpp](code/proxy_config.cpp)：全量代理配置解析与越界前置拦截；
- [review_upstream.hpp](code/review_upstream.hpp) / [review_upstream.cpp](code/review_upstream.cpp)：非阻塞多连接 `poll` 测试后端（支持 `/fast`、`512 KiB /large` 及关闭端口）；
- [spill_file.hpp](code/spill_file.hpp) / [spill_file.cpp](code/spill_file.cpp)：懒创建 `/tmp/day021-spill-*` 溢写与 `close + unlink` 清理；
- [proxy_session.hpp](code/proxy_session.hpp) / [proxy_session.cpp](code/proxy_session.cpp)：单连接状态机（Token `ACCESS` 门禁 -> 非阻塞建连 `502` -> 响应头版本过滤注入 -> 有界 RAM / 磁盘 / `EPOLLIN` 背压流泵）；
- [proxy_worker.hpp](code/proxy_worker.hpp) / [proxy_worker.cpp](code/proxy_worker.cpp)：`epoll` Worker 事件循环、`CMD_QUIT` 摘除监听、超时强制排空收尾；
- [proxy_master.hpp](code/proxy_master.hpp) / [proxy_master.cpp](code/proxy_master.cpp)：共享监听 socket、多代 `fork()`、`ready_pipe` 握手、坏配置拦截与子进程回收；
- [review_scenarios.hpp](code/review_scenarios.hpp) / [review_scenarios.cpp](code/review_scenarios.cpp) / [main.cpp](code/main.cpp)：三组周复盘边界验证编排。

### 在 Linux 或 WSL2 构建并运行测试

```bash
(
  set -euo pipefail
  build=$(mktemp -d /tmp/day021-build-XXXXXX)
  trap 'rm -rf -- "$build"' EXIT
  cmake -S step2/week-03-nginx/day-021-proxy-lifecycle-lab/code -B "$build"
  cmake --build "$build" --parallel 4
  (cd "$build" && ctest --output-on-failure -V)
  ls /tmp/day021-spill-* 2>/dev/null || echo "SPILL_LEFT=0"
)
```

### 实测输出（WSL2 Ubuntu 20.04 / Linux 6.6.87 / GCC 9.4.0 / CMake 3.16.3）

在 WSL2 Ubuntu 20.04（`g++ 9.4.0`、`cmake 3.16.3`、`-Wall -Wextra`）下零警告编过并运行全部 3 项 CTest，实测输出如下：

```text
1: === Scenario 1: reload_under_slow_client ===
1: [master] proxy listening 127.0.0.1:46193 config=v1 upstream_port=36331
1: [worker gen=1 pid=898 config=v1] ready and polling listen_fd
1: [slow client] received Gen-1 headers (pid=898, tag=tag-v1), pausing mid-stream
1: [master] spawning generation=2 config=v2 filter_tag=tag-v2
1: [worker gen=2 pid=899 config=v2] ready and polling listen_fd
1: [worker gen=1 pid=898] CMD_QUIT received: closed listen_fd, active_conns=1
1: [overlap] gen1_alive=1 gen2_alive=1
1: [new client /fast] gen2_tag=1 gen2_header=1 fast_ok=1 bad_token_403=1
1: [worker gen=1 pid=898] all active proxy connections drained, exiting cleanly
1: [slow client done] bytes=524288 hash_match=1
1: [master] reaped drained worker gen=1 pid=898
1: [master] reaped stopped worker gen=2 pid=899
1: PASS: Scenario 1 verified end-to-end reload under slow 512KiB download + Gen-2 routing.
1/3 Test #1: day021_reload_under_slow_client ..........   Passed    0.06 sec

2: === Scenario 2: invalid_config_and_bad_upstream ===
2: [master] proxy listening 127.0.0.1:39281 config=v1 upstream_port=37901
2: [worker gen=1 pid=902 config=v1] ready and polling listen_fd
2: [master] reload rejected (worker_processes must be in [1, 8]), keeping generation=1 config=v1
2: [bad config] reload_ok=0 gen=1 still_pid1=1 fast_200=1
2: [master] spawning generation=2 config=v2-dead filter_tag=tag-v2
2: [worker gen=2 pid=903 config=v2-dead] ready and polling listen_fd
2: [worker gen=1 pid=902] CMD_QUIT received: closed listen_fd, active_conns=0
2: [worker gen=1 pid=902] all active proxy connections drained, exiting cleanly
2: [dead upstream] gen2_502=1 gen2_hdr=1
2: [master] reaped drained worker gen=1 pid=902
2: [master] reaped stopped worker gen=2 pid=903
2: PASS: Scenario 2 verified bad-config rollback and 502 upstream isolation.
2/3 Test #2: day021_invalid_config_and_bad_upstream ...   Passed    0.02 sec

3: === Scenario 3: slow_client_shutdown_timeout ===
3: [master] proxy listening 127.0.0.1:45075 config=v1 upstream_port=43021
3: [worker gen=1 pid=906 config=v1] ready and polling listen_fd
3: [stuck client] got Gen-1 headers, stopped reading
3: [master] spawning generation=2 config=v2 filter_tag=tag-v2
3: [worker gen=2 pid=907 config=v2] ready and polling listen_fd
3: [worker gen=1 pid=906] CMD_QUIT received: closed listen_fd, active_conns=1
3: [gen2 fast] served 200 OK while Gen-1 draining stuck client
3: [worker gen=1 pid=906] worker_shutdown_timeout reached with 1 active connections, tearing down
3: [master] reaped drained worker gen=1 pid=906
3: [stuck client] saw_eof=1 received_bytes=8130 (< 524288)
3: [master] reaped stopped worker gen=2 pid=907
3: PASS: Scenario 3 verified worker_shutdown_timeout tears down stuck client cleanly.
3/3 Test #3: day021_slow_client_shutdown_timeout ......   Passed    0.17 sec

100% tests passed, 0 tests failed out of 3
SPILL_LEFT=0
```

对照周复盘验收标准与运行前预测：
- **旧连接与新请求边界（Scenario 1）**：`gen=1` 在收到 `CMD_QUIT` 时仍握着慢下载连接（`active_conns=1`），立即关掉 `listen_fd`；期间新来的合法与非法 Token 请求全部精确路由给 `gen=2`（`tag-v2` 正常 `200`，错 Token 拦截 `403`）；慢客户端随后从 `gen=1` 收足 `524,288` 字节（`hash_match=1`）触发 `gen=1` 优雅退出。
- **错误配置与宕机后端边界（Scenario 2）**：非法配置（`worker_processes=0`）直接被拦在 `reload()` 之外，`gen=1` PID 原封不动；切至关闭后端端口的配置后，`gen=2` 稳定以 `502 Bad Gateway` 收口。
- **慢客户僵死超时边界（Scenario 3）**：在无磁盘溢写配置下，`gen=1` 在 `150ms` 到达后主动拆掉滞留慢连接并退出，卡死客户端仅收到 `8130` 字节后即见 `EOF`，且系统遗留零临时文件（`SPILL_LEFT=0`）。

*(注：本实验已完整验证于 WSL2 Linux x86_64 环境，未在原生 macOS `kqueue` 或 Windows 下编译运行。)*

## 5. Week 03 完成验收检查表

- [x] **控制面热切换与回滚**：两代并存时老连接不断流、新请求全入新代、非法配置原地保持旧代、卡死老代按 `worker_shutdown_timeout` 硬收口。
- [x] **请求流水线与门禁**：`ACCESS` 阶段截断无权限流量，`write_event_handler` 或非阻塞状态机让出/恢复而不阻断同 Worker 健康连接。
- [x] **有界缓冲与溢写**：内存上限锁定、FIFO 磁盘溢写与禁盘 `EPOLLIN` 背压验证通过，全部临时文件按连接退场彻底 `unlink`。
- [x] **过滤器顺序与头改写**：`Content-Length` 清零、压缩与 Chunked、头注入顺序验证通过，`flush` 与 `last_buf` 边界清晰。

## 6. 练习与自测

- **综合挑战 A**：把 Scenario 1 中的 `worker_processes` 升至 `2`，测试多 Worker 并发时是否会有任何 `accept4` 惊群异常或跨进程通道关闭失误。
- **综合挑战 B**：在 `ProxySessionOps` 中为 `upstream_port` 增加“多后端节点列表 + `next_upstream` 故障转移”支持（结合 Day 18）：允许 `header_sent == false` 之前连接 `dead_port` 失败时切到第二台 `ReviewBackendServer`，但验证一旦发出 `X-Proxy-Gen` 头之后再遇到上游断流则禁止切换。

<details>
<summary>Week 03 总结自测题与答案（点击展开）</summary>

1. **为什么反向代理必须在“Worker 退出监听”之前等待新 Worker 写完就绪信号，同时在“连接关闭或 Worker 超时退出”时清理临时溢写文件？**
   > 前者保证在任何毫秒窗口内系统都至少有一代完整初始化并监听中的 Worker，消除端口真空期；后者保证即使用户在中途断开或者触发强杀边界，已占用的本地盘与文件描述符也能归零，不让多次热更新演化为磁盘与 FD 泄漏事故。
2. **对比 Week 02（Muduo 多线程 Reactor）与 Week 03（NGINX 多进程代理），两套系统在“隔离故障与扩展核心数”上各自选了什么路线？**
   > Muduo 选用单进程多线程 + `one loop per thread`，连接状态都在同一进程堆空间内，线程间靠 `eventfd` 投递任务共享对象；NGINX 选用 Master 管理 + 多独立 Worker 进程共享监听 socket，靠进程级地址空间隔离避免单个模块或配置升级波及全量在线长连接，并借助 `fork()` 天然实现双代平滑共存。

</details>

## 7. 模式卡片与下周预告

- **本周模式卡片**：Two-Generation Shared-Listener Reverse Proxy（双代共享监听、有界缓冲且生命周期闭环的可重载反向代理）
- **下周预告 · Week 04 · gRPC（Day 22 — Proto 接口与消息成帧）**：[Step 2 路线图 · W4 gRPC](../../ROADMAP.md#w4--grpc)——从 NGINX 的 HTTP/1.1 反向代理跨入强契约的 RPC 时代，拆解 gRPC 如何把 Protobuf 消息封装进 Length-Prefixed Message 与 HTTP/2 `DATA` 帧边界。
