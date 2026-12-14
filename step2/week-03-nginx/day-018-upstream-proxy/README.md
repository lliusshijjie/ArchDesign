---
day: "18"
week: 3
delivered_on: "2026-12-14"
title: "Upstream 连接和代理状态机"
tool: "NGINX release-1.28.0"
source:
  - "src/http/ngx_http_upstream.c: ngx_http_upstream_init_request, ngx_http_upstream_connect, ngx_http_upstream_send_request, ngx_http_upstream_process_header, ngx_http_upstream_send_response, ngx_http_upstream_next, ngx_http_upstream_finalize_request"
  - "src/http/modules/ngx_http_proxy_module.c: ngx_http_proxy_handler, ngx_http_proxy_create_request, ngx_http_proxy_process_status_line"
patterns:
  - "把一次代理转发拆分为 Connecting -> SendingRequest -> ReadingHeader -> StreamingBody 显式状态机"
  - "以 header_sent（响应头已发出）作为不可逆提交边界，截断发体阶段的 next_upstream 退避重试"
  - "连接阶段拒绝收口在 upstream_connect（502），读头超时收口在 upstream_read_header（504）"
  - "头已发出的发体阶段超时不再吐 504，只能置错于 upstream_read_body 并关闭下游截断流"
prerequisites:
  - "Week 03 导读"
  - "Day 16 HTTP phase 与请求恢复"
  - "Day 17 请求内存池与清理"
estimated_minutes: 105
primary_language: "C++20"
environment: "Linux / WSL2"
---

# Day 18 · Upstream 连接和代理状态机

> 反向代理的生死边界画在“是否已经向客户端发出响应头（`header_sent`）”这一行：在发出响应头之前，上游连接被拒（`ECONNREFUSED`）或读响应头超时（`504`）都可以安全调用 `next_upstream` 切换下一台后端，最终统一由网关生成 `502`/`504`；一旦把 `200 OK` 响应头写进了下游 socket，重试大门便彻底关上——此时上游再卡死只能截断连接，而绝不能在体部半途夹塞一条 `504`。

## 0. 工程问题与运行前预测

反向代理上线后，后端节点抖动、慢接口卡死或进程假死是最常态的线上故障，状态机设计一旦含糊就会制造出四类高危 Bug：

1. **连接被拒与读头超时全部混成 500**：调用方分不清是“后端端口没起（`502`）”还是“后端收了请求不吐头（`504`）”，监控告警完全失真；
2. **`header_sent` 之后还在做 `proxy_next_upstream`**：第一台后端刚给下游吐完 `HTTP/1.1 200 OK` 和 16 字节响应体就卡死，代理竟然又重连第二台后端把第二份 `HTTP/1.1 200 OK` 接进同一个响应体里，导致客户端解析彻底错乱甚至重复扣款；
3. **体部超时强行向下游补写 `504 Gateway Timeout`**：客户端以为自己在收文件正文，突然读到一段文本 `HTTP/1.1 504...` 被拼进了下载二进制里；
4. **同步阻塞 `connect()`**：一条死 IP 触发长达数十秒的内核 SYN 重传，把整个单线程 Worker 钉死在状态机入口。

今天通过真实回环 TCP socket 与 `epoll` 状态机实验，回答**连接拒绝与读取超时时，分别在哪层结束请求**，聚焦四个问题：

1. 非阻塞 `connect()` 遇到已关闭端口时，`EPOLLOUT | EPOLLERR` 与 `getsockopt(SO_ERROR)` 如何在 `upstream_connect` 层捕获 `ECONNREFUSED` 并收敛为 `502`（或切下一台节点）？
2. 后端已经 `accept` 却迟迟不回 `\r\n\r\n` 响应头，超时由哪个阶段接管？为什么此时还能安全切换节点，全失败则收敛为 `504`？
3. 一旦从上游读到 `\r\n\r\n` 并把响应头写回下游客户端，`header_sent` 置位后如果读取剩余 body 再次超时，状态机在哪个层终结请求？为什么严禁重试和重发状态码？
4. 为什么下游收到了 `200 OK` + 部分 body + EOF 而不是 `504` 文本？

### 运行前预测

- **预测 1（连接拒绝与头前故障转移）**：单独连接已关闭的回环端口时，`connect()` 路径在 `upstream_connect` 层拿到 `ECONNREFUSED` 并返回 `502 Bad Gateway`（`attempts=1`、`header_sent=0`）；而在 `[dead_port, healthy_backend]` 池上开启 `retry_on_error` 时，第一台失败触发 `next_upstream`，`attempts=2` 从第二台拿到 `200 OK`。
- **预测 2（读响应头超时）**：后端处于 `kHangBeforeHeader` 模式时，`UpstreamProxy` 停在 `kReadingHeader`，等待 `read_timeout_ms=150` 后直接于 `upstream_read_header` 层结束请求并返回 `504 Gateway Timeout`（`header_sent=0`）。
- **预测 3（头已发后的体部超时边界）**：对 `[kHangMidBody, backup]` 开启 `retry_on_timeout=true`，第一台后端发完 `200 OK`（`Content-Length: 100`）与 `PARTIAL_16_BYTES` 后挂死；`header_sent` 已置为 `1`，`150ms` 超时触发后代理**绝不**重试 `backup`（`backup_calls=0`、`attempts=1`），也不会补写 `504`，而是在 `upstream_read_body` 层直接关闭下游流让客户端收到 `EOF`。

## 1. 架构设计：Upstream 四段状态机与不可逆边界

`ProxySession` 以单条 `epoll` 事件循环串联下游请求接入与上游 peer 轮询切换：

```mermaid
stateDiagram-v2
    [*] --> kConnecting: startNextPeer() 非阻塞 connect
    kConnecting --> kSendingRequest: 可写且 SO_ERROR == 0
    kConnecting --> nextPeer: ECONNREFUSED / 超时 且 header_sent==0
    kSendingRequest --> kReadingHeader: 请求头完整写完
    kReadingHeader --> kStreamingBody: 读到 \r\n\r\n，转发头并置 header_sent=true
    kReadingHeader --> nextPeer: 超时/断流 且 header_sent==0
    kStreamingBody --> kDone: 收到完整 Content-Length 或 EOF
    kStreamingBody --> kFailed: 读取超时 / 半截断流（ended_layer=upstream_read_body，禁重试）
    nextPeer --> kConnecting: 尚有候选节点且策略允许
    nextPeer --> kFailed: 节点耗尽 -> 502 (connect) / 504 (read_header)
```

各终止分层、状态标志与客户端观测现象对照：

| 终止分层 (`ended_layer`) | `header_sent` 状态 | 触发原因 | 是否允许 `next_upstream` | 下游最终收到 |
|---|---|---|---|---|
| `upstream_connect` | `false` | `ECONNREFUSED` / `connect_timeout` 且候选耗尽 | **允许**（受 `retry_on_error`/`timeout` 控制） | `502 Bad Gateway`（拒绝）或 `504`（超时） |
| `upstream_read_header` | `false` | 后端不回 `\r\n\r\n` 直到 `read_timeout` 到期 | **允许**（注意非幂等 POST 需在策略层面谨慎配置） | `504 Gateway Timeout` |
| `upstream_read_body` | **`true`** | 响应头已发出，体部读超时或后端半途断连 | **严禁重试**（请求结果已向客户端部分提交） | 已发出的 `200 OK` 头 + 部分 Body + TCP `EOF` 截断 |
| `completed` | `true` | 完整收到约定长度响应并送达客户端 | N/A | 完整 `200 OK` 与全部 Body |

## 2. 上游 NGINX 源码走读（`release-1.28.0`）

对应实现集中在 `upstream` 通用框架与 `proxy` 协议模块两份核心代码里：

1. **通用 Upstream 生命周期发动机**：[`src/http/ngx_http_upstream.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_upstream.c)
   - `ngx_http_upstream_init_request()`：创建 `r->upstream` 状态结构体、构造要发往后端的请求链（调用协议钩子 `u->create_request`），随后通过负载均衡器选取后端地址并启动连接。
   - `ngx_http_upstream_connect()`：通过 `ngx_event_connect_peer()` 发起非阻塞 TCP `connect`，挂上连接超时定时器 `proxy_connect_timeout`；一旦可写即转入 `ngx_http_upstream_send_request()` 写请求并挂 `proxy_send_timeout`。
   - `ngx_http_upstream_process_header()`：从上游读数据并调用协议回调 `u->process_header` 切出响应头；读满前每轮重置 `proxy_read_timeout`。只要响应头还没发往下游，任何 `ECONNREFUSED`、`ETIMEDOUT` 或异常 EOF 都会调 `ngx_http_upstream_next()` 切换下一台节点，若无候选节点可用，则分别以 `502` / `504` 交给 `ngx_http_upstream_finalize_request()` 结束。
   - `ngx_http_upstream_send_response()`：一旦通过 `ngx_http_send_header(r)` 把响应头交给过滤器写向下游，`r->header_sent` 即变为真；之后如果再触发读体部超时或中断，状态流直接结束请求并置断连错误，**不会**再走 `ngx_http_upstream_next()`。
2. **HTTP 协议适配插件**：[`src/http/modules/ngx_http_proxy_module.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/modules/ngx_http_proxy_module.c)
   - `ngx_http_proxy_handler()` 作为 `CONTENT` 阶段处理器把控制权转入 `ngx_http_upstream_init(r)`，并注入了如何拼装反代请求头（`ngx_http_proxy_create_request`）、如何逐行解析上游状态行（`ngx_http_proxy_process_status_line`）等回调，从而让同一套 `upstream` 状态机也能复用在 FastCGI、uWSGI、gRPC 上。

### 同步核对上游符号的检索命令

```bash
rg -n "ngx_http_upstream_init_request|ngx_http_upstream_connect|ngx_http_upstream_send_request|ngx_http_upstream_process_header|ngx_http_upstream_next" \
  src/http/ngx_http_upstream.c
rg -n "ngx_http_proxy_handler|ngx_http_proxy_process_status_line" \
  src/http/modules/ngx_http_proxy_module.c
```

### 可迁移的 5 项工程手法

1. **以客户端可见性划分“可重试提交点”**：不只代理层，RPC 网关与消息转发也必须把“首字节响应尚未提交给调用方”作为自动重试边界（对照 gRPC Day 27 的 Retry Commit Boundary）。
2. **协议无关状态机 + 协议回调解耦**：通用状态机只管连接、超时、缓冲与 `next` 选路，具体如何编码请求与解析状态行全部拆给模块回调。
3. **`SO_ERROR` 二次体检消除假连接就绪**：非阻塞 `connect()` 返回 `EINPROGRESS` 后，`epoll` 报 `EPOLLOUT` 既可能是连接成功也可能是异步 `ECONNREFUSED`，必须立即查 `getsockopt(SOL_SOCKET, SO_ERROR)` 才能定性。
4. **超时时钟按阶段独立清零重置**：`connect_timeout`、`send_timeout` 与每次收到可读字节后重置的 `read_timeout` 分阶段生效，区分“连不上”、“发不动”和“回不出”。
5. **错误归因精确落到状态层**：暴露 `ended_layer`（对应 NGINX 日志 `$upstream_status` / `$upstream_response_time`），运维一看就知道问题是出在建连、等首包还是传体中断。

### 不适用边界（反例）

- **全双工长流或消息帧多路复用协议（如 HTTP/2 后端流、WebSocket 双向帧隧道）**：传统半双工 `send request -> process header -> stream body` 三段状态机默认响应跟着一次单向请求头结束；双向全双工通道需要像 Day 19/23 那样独立并行维护双向读写泵，而不是先切头再切体。
- **需要“体部断点续传透明拼接”的特殊下载代理**：如果在 `header_sent == true` 且带 `Range` 协议的前提下仍希望后端失败时由代理内部无感拼好后段，必须在应用层自持 `Range` 偏移重新发起后端分段请求，而不是沿用 NGINX 原生的单请求状态机。

## 3. 故障定位表与 PR 评审练习

### 第一断点定位表

| 故障现象 | 第一断点检查点 | 常见根因 | 修复方向 |
|---|---|---|---|
| 连接关闭的后端在压测里直接返 `200` 空白或阻塞到超时才报错 | `ProxySession::handleUpstreamEvent()` 的 `kConnecting` | 收到 `EPOLLOUT` 就直接切 `kSendingRequest`，没检查 `getsockopt(SO_ERROR)` 导致后续 `send()` 才报错 | 切出 `kConnecting` 前强制检查 `SO_ERROR == 0`，非零按建连失败处理 |
| 后端已断流，代理却一直在 `kStreamingBody` 死等至超时 | `ProxySession::readUpstreamBytes()` 的 `eof` 分支 | `Content-Length: 100` 但只发 16 字节后收到 `recv == 0`，只判断了 `length_satisfied` 却没拦截 `eof` | `eof && body < Content-Length` 时立即判定 `premature_eof_mid_body` 终止流 |
| 后端传体一半超时，客户端收到的下载文件末尾竟多出一截 `HTTP/1.1 504...` | `ProxySession::failSession()` / `handleTimeout()` | 统一错误处理忘了判断 `outcome_.header_sent`，把 `504` 错误包写进了已开启的响应体 | `header_sent` 一旦为真，严禁调 `sendErrorResponse`，直接断流收口 |
| 第一台慢后端 `200 OK` 发了半截超时后，后台第二台冗余后端居然又被调用了（`POST` 重复写入） | `ProxySession::canRetry()` | 只检查了 `next_peer_idx_ < peers_.size()`，忘记把 `if (outcome_.header_sent) return false;` 作为硬前提 | 把 `!outcome_.header_sent` 置为所有 `next_upstream` 路径的第一前置拦截 |

### PR 变更评审练习

假设同事为了“提高可用性，尽量不让客户端看到断流”，提交了如下补丁：

```cpp
bool ProxySession::canRetry(bool is_timeout) {
    if (next_peer_idx_ >= peers_.size()) {
        return false;
    }
    return is_timeout ? policy_.retry_on_timeout : policy_.retry_on_error;
}
```

如果把 `if (outcome_.header_sent) return false;` 删掉，并允许在 `kStreamingBody` 超时调用 `startNextPeer()`，线上会发生什么破坏？
- **评审结论（Must Request Changes）**：
  1. **响应流协议污染**：下游客户端早就收到了第一台服务器发出的 `HTTP/1.1 200 OK`、`Content-Length` 与前 16 字节正文；此时重新连向第二台后端，`startNextPeer()` 会把第二台完整的 `HTTP/1.1 200 OK\r\n...` 当成第一台正文的第 17 字节接着往同一个 socket 里写，彻底破坏 HTTP 帧结构；
  2. **非幂等操作双写风险**：对于扣费/下单等请求，第一台后端可能已经落库只是回传响应慢或半途抖动，头后重试会让第二台后端再次执行业务逻辑。

## 4. C++20 实验与实时验证

实验源码位于 [code/](code/)，零第三方库依赖：

- [CMakeLists.txt](code/CMakeLists.txt)：Linux 平台检查、链接 `Threads::Threads` 并配置 3 组 CTest 用例；
- [mock_upstreams.hpp](code/mock_upstreams.hpp) / [mock_upstreams.cpp](code/mock_upstreams.cpp)：用独立回环 `MockUpstreamServer` 模拟健康节点、收完请求头不回头的 `kHangBeforeHeader`、发出头和 16B 正文后卡死的 `kHangMidBody`，以及通过立即关闭已绑定回环端口制造稳定 `ECONNREFUSED`；
- [upstream_proxy.hpp](code/upstream_proxy.hpp) / [upstream_proxy.cpp](code/upstream_proxy.cpp)：实现单线程非阻塞 `epoll` 代理状态机、分阶段超时、真实 `SO_ERROR` 检测、`header_sent` 提交界线与 `ended_layer` 归因；
- [proxy_scenarios.hpp](code/proxy_scenarios.hpp) / [proxy_scenarios.cpp](code/proxy_scenarios.cpp) / [main.cpp](code/main.cpp)：三组端到端故障验证用例。

### 在 Linux 或 WSL2 构建并运行测试

```bash
(
  set -euo pipefail
  build=$(mktemp -d /tmp/day018-build-XXXXXX)
  trap 'rm -rf -- "$build"' EXIT
  cmake -S step2/week-03-nginx/day-018-upstream-proxy/code -B "$build"
  cmake --build "$build" --parallel 4
  (cd "$build" && ctest --output-on-failure -V)
)
```

### 实测输出（WSL2 Ubuntu 20.04 / Linux 6.6.87 / GCC 9.4.0 / CMake 3.16.3）

在 WSL2 Ubuntu 20.04（`g++ 9.4.0`、`cmake 3.16.3`、`-Wall -Wextra`）下零警告编过并运行全部 3 项 CTest，实测输出如下：

```text
1: === Scenario 1: connect_refused_and_failover ===
1: [single closed port] status=502 ended_layer=upstream_connect attempts=1 header_sent=0 err=Connection refused
1: [next_upstream failover] status=200 ended_layer=completed attempts=2 selected=healthy-peer body_bytes=15
1: PASS: Scenario 1 verified upstream_connect 502 and pre-header next_upstream failover.
1/3 Test #1: day018_connect_refused_and_failover ...   Passed    0.00 sec

2: === Scenario 2: header_read_timeout_504 ===
2: [header timeout] status=504 ended_layer=upstream_read_header header_sent=0 attempts=1 err=header_read_timeout
2: PASS: Scenario 2 verified 504 Gateway Timeout converged in upstream_read_header.
2/3 Test #2: day018_header_read_timeout_504 ........   Passed    0.15 sec

3: === Scenario 3: mid_body_timeout_post_header ===
3: [mid-body timeout] http_status=200 ended_layer=upstream_read_body header_sent=1 attempts=1 backup_calls=0 body_bytes=16 client_saw_eof=1
3: PASS: Scenario 3 verified post-header boundary blocks next_upstream and closes stream cleanly.
3/3 Test #3: day018_mid_body_timeout_post_header ...   Passed    0.15 sec

100% tests passed, 0 tests failed out of 3
```

对照运行结果与运行前预测：
- **Scenario 1**：单节点关闭端口停在 `upstream_connect`（`status=502`, `err=Connection refused`）；加挂第二台健康后端后自动故障转移成功（`attempts=2`, `selected=healthy-peer`, `status=200`）。
- **Scenario 2**：后端收头不回包在 `150ms` 后精准收口在 `upstream_read_header`（`status=504`, `header_sent=0`）。
- **Scenario 3**：第一台后端下发 `200 OK` 与 `16` 字节后卡死，`150ms` 后虽设了 `retry_on_timeout=true`，但因 `header_sent=1`，备用后端 `backup_calls=0`，请求停在 `upstream_read_body`，客户端见到流截断 `EOF`。

*(注：本实验已完整验证于 WSL2 Linux x86_64 环境，未在原生 macOS `kqueue` 或 Windows IOCP 下编译运行。)*

## 5. 迁移检查表

- **接口与生命周期**：代理网关是否区分了 `connect_timeout`、`send_timeout` 与每包重置的 `read_timeout`？`header_sent` 标志是否位于不可逆转状态？
- **测试覆盖**：是否同时验证了真实内核 `ECONNREFUSED`（502）、读头挂起（504）、以及“头已发出但体卡死”（禁重试且不混入 `504`）三种状态机路径？
- **可观测性**：访问日志是否分别记录了 `ended_layer`、候选重试次数 `attempts`、`header_sent` 以及下游可见 HTTP 状态码？

## 6. 练习与自测

- **基础题**：在 Scenario 1 Part B 里把 `single_policy.retry_on_error` 设为 `false`，运行并观察为何即使用两台后端，单次 `Connection refused` 也会立刻以 `502` 终止而不再尝试 `healthy-peer`。
- **进阶题**：在 `MockUpstreamServer` 里增加一种“收到请求后返回 `HTTP/1.1 502 Bad Gateway` 文本页”的模式，并给 `ProxyPolicy` 添加 `retry_on_http_502` 开关（对照 NGINX 的 `proxy_next_upstream http_502`）：只有当后端还未通过代理向下游吐出这个 `502` 头时，才切换下一台健康后端。
- **挑战题**：给 `ProxySession` 增加基于 `HTTP Keep-Alive` 空闲连接池复用的状态过渡：首次尝试复用旧空闲后端 socket 时如果刚发送完请求就读到后端静默关闭导致的 `EOF`（`stale keepalive`），验证在 `header_sent == false` 前自动重建一次连接的能力。

<details>
<summary>自测题与答案（点击展开）</summary>

1. **为什么同样叫“读超时”，发生在 `ReadingHeader` 会吐 `504`，而发生在 `StreamingBody` 却不能吐 `504`？**
   > HTTP/1.1 响应报文在一条 TCP 流里只允许存在一个状态行和一组响应头。`ReadingHeader` 超时时，网关还没向客户端发送过一个字节的响应头，所以由网关代为构造并下发 `504 Gateway Timeout`；一旦进入了 `StreamingBody`，之前的 `200 OK` 和响应头早已经发给客户端甚至被客户端解析了，网关不可能收回已发字节，唯一合法的失败语义是直接关闭或 reset 下游流，让客户端通过 `recv() == 0` 察觉正文长度不足（`Content-Length` 不匹配或 chunked 缺少 `0\r\n\r\n`）。
2. **如果上游后端的 `connect()` 已经拒绝连接（`ECONNREFUSED`），为什么不能永远无条件重试非幂等请求？什么条件下 `ECONNREFUSED` 重试是安全例外？**
   > 通常 `POST` 等非幂等请求禁止重试是怕请求已经被上台服务器执行。但如果是 TCP 握手 `ECONNREFUSED`（内核明确返回 RST，没有任何业务代码接到过 SYN），请求字节根本还没发出去，因此在明确判定为未建立连接的失败（`upstream_connect` 错误，而非超时或建连后断流）时，连同 NGINX `non_idempotent` 保护默认区分对待也很安全——但一旦跨越了 `send()`，非幂等请求的超时绝不能盲目重发。
3. **本实验中 `reserveClosedLoopbackPort()` 绑定随机端口再立刻关闭，它在真实内核上为什么能稳定模拟连接拒绝而不是等超时？**
   > 因为目的 IP 是本地回环 `127.0.0.1` 且端口已经没有监听 socket，内核收到 `SYN` 后会立刻回 `RST` 包，非阻塞 `connect()`（或紧随其后的 `EPOLLOUT | EPOLLERR`）在亚毫秒内就会触发 `SO_ERROR == ECONNREFUSED`，不需要傻等到 `connect_timeout` 到期。

</details>

## 7. 模式卡片与下节预告

- **模式名称**：Two-Phase Upstream State Machine with Commit Fence（带提交边界栅栏的上游代理状态机）
- **核心不变量**：`header_sent == false` 允许错误归因切换与重写网关状态码（`502`/`504`）；`header_sent == true` 锁死下游响应语义，故障只能在体部流直接断连收尾。
- **下节预告 · Day 19**：[缓冲、临时文件与慢客户端](../../ROADMAP.md#w3--nginx)——今天我们假设客户端读得足够快，明天放慢下游读取速度并固定后端吐出速率，看看当上下游流速严重失配时，NGINX 的 `event_pipe` 如何用有界内存缓冲和临时文件防止慢客户端拖垮整进程内存。
