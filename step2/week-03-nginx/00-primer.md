---
week: 3
theme: "NGINX 反向代理与事件驱动架构"
days: "15–21"
status: ready
---

# Week 03 入门 · NGINX 反向代理与事件驱动架构

从一个持续运行的 HTTP 反向代理开始。一条大文件下载正慢速回传，运维此时执行配置重载；紧接着新请求进入，上游返回头先到但下游客户端读得很慢，过滤器链要改写响应头并限制内存与临时文件占用。本周沿着这条主线，看 NGINX 如何在长生命周期下管理进程世代、分阶段状态机、请求内存池和有界代理缓冲。

阅读固定参考 NGINX `release-1.28.0`。上游采用 C 语言编写，本周配套实验全部采用自包含的 C++20 工程实现，在 Linux 或 WSL2 上运行。进入本章前，可以把 Week 02 里 Muduo 的“多线程共享一个进程 + 连接归属 `EventLoop`”与 NGINX 的“多进程共享监听 socket + 单进程非阻塞状态机”对照着看。 [NGINX release-1.28.0](https://github.com/nginx/nginx/releases/tag/release-1.28.0) · [Week 02 · Muduo 导读](../week-02-muduo/00-primer.md)

## 先画一条请求与重载的两条主线

```mermaid
flowchart LR
    subgraph 控制面["控制面 · Master / Worker 世代切换"]
        M[Master 进程] -->|校验并构建新配置| N[拉起新一代 Worker]
        M -->|发送 CMD_QUIT| O[老一代 Worker]
        O -->|关闭监听 fd 并排空旧连接| E[安全退出]
    end
    subgraph 数据面["数据面 · 单 Worker 请求处理"]
        L[共享监听 Socket] --> W[Worker epoll 接管连接]
        W --> P[HTTP 11 个 Phase 推进与异步让出]
        P --> U[Upstream 建立后端连接]
        U --> B[event_pipe 有界缓冲与落盘阈值]
        B --> F[Header / Body Filter Chain]
        F --> C[写回下游客户端]
        P -.->|统一绑定生命周期| R[ngx_pool_t 请求内存池]
    end
```

NGINX 的稳定性来自两条职责分离：控制面由 `master` 持有配置校验权、监听端口与世代协调权，`worker` 只在就绪后承接新连接并在收到优雅退出指令后立刻停接新连接；数据面则在单个 `worker` 的事件循环内通过状态机与可挂载回调推进，不把长阻塞留在主循环里。

## 按七个问题读源码

| 单元 | 读完能解释什么 | 从哪里开始 |
|---|---|---|
| Day 15 · Master、worker 与配置重载 | 配置重载时，`master` 怎样先验配置再拉起新一代 `worker`？旧 `worker` 为什么不立刻杀掉，新请求又如何只落到新一代？ | 对照进程主循环与通道命令： [ngx_process_cycle.c](https://github.com/nginx/nginx/blob/release-1.28.0/src/os/unix/ngx_process_cycle.c) · [ngx_channel.c](https://github.com/nginx/nginx/blob/release-1.28.0/src/os/unix/ngx_channel.c) · [ngx_cycle.c](https://github.com/nginx/nginx/blob/release-1.28.0/src/core/ngx_cycle.c) · [ngx_connection.c](https://github.com/nginx/nginx/blob/release-1.28.0/src/core/ngx_connection.c) |
| Day 16 · HTTP phase 与请求恢复 | 11 个 HTTP phase 如何按顺序调度？遇到限流、子请求或等待 I/O 时，phase 引擎怎样让出控制权并在事件到达后从断点恢复？ | 从核心 phase 引擎与请求驱动入手： [ngx_http_core_module.c](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_core_module.c) · [ngx_http_request.c](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_request.c) |
| Day 17 · 请求内存池与清理 | 小块对齐分配、大块直配与自定义 cleanup 链表怎样绑定同一条请求生命周期，保证异常中止也不漏文件描述符或外部资源？ | 从内存池分配与请求销毁路径追查： [ngx_palloc.c](https://github.com/nginx/nginx/blob/release-1.28.0/src/core/ngx_palloc.c) · [ngx_http_request.c](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_request.c) |
| Day 18 · Upstream 连接和代理状态机 | 下游读头与上游连写分别由哪个事件处理器推进？连接被拒、读上游超时或需要切下一台后端时，状态在哪个层级收敛？ | 从通用 upstream 框架与 proxy 模块入手： [ngx_http_upstream.c](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_upstream.c) · [ngx_http_proxy_module.c](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/modules/ngx_http_proxy_module.c) |
| Day 19 · 缓冲、临时文件与慢客户端 | 上游远快于下游时，内存缓冲怎样在背压、停读上游与写入临时文件之间切换，防止单个慢客户端拖垮整进程内存？ | 对照事件管道与写缓冲控制： [ngx_event_pipe.c](https://github.com/nginx/nginx/blob/release-1.28.0/src/event/ngx_event_pipe.c) · [ngx_http_upstream.c](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_upstream.c) |
| Day 20 · 响应过滤器链 | Header 过滤器和 Body 过滤器如何以静态编译期链表串联？为什么要先改头再切分数据块，`last_buf` 与 `flush` 标记分别决定什么？ | 从过滤器注册顺序与头/写过滤器入手： [ngx_http.c](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http.c) · [ngx_http_header_filter_module.c](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_header_filter_module.c) · [ngx_http_write_filter_module.c](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_write_filter_module.c) |
| Day 21 · 周复盘：可重载反向代理 | 如何把多代热重载、phase 调度、内存池、upstream 缓冲与过滤器链组合成可验证的小型反向代理，并在慢客户端和错误配置下守住边界？ | 查看本周实验与验收要求： [每日实验与验收](../ROADMAP.md#w3--nginx) |

## 在 Linux 或 WSL2 对照上游源码

本周的 7 个配套实验均基于标准 Linux/POSIX 与 C++20 `epoll`、Unix 域套接字和多进程机制独立实现，**无需在本地编译完整的 NGINX 源码**即可运行和通过 `ctest` 验证。

若想在本地同步检索 `release-1.28.0` 上游符号位置，可在 Linux 或 WSL2 的临时目录中浅克隆一次仓库（退出子 Shell 后自动清理，不占用仓库目录）：

```bash
(
  set -e
  ngx_tmp=$(mktemp -d)
  trap 'rm -rf -- "$ngx_tmp"' EXIT
  git clone --depth 1 --branch release-1.28.0 https://github.com/nginx/nginx.git "$ngx_tmp/nginx"
  rg -n "ngx_master_process_cycle|ngx_worker_process_cycle|ngx_close_listening_sockets" \
    "$ngx_tmp/nginx/src/os/unix/ngx_process_cycle.c"
)
```

## 周复盘验收

- **平滑重载与故障拦截。** 在慢请求进行时重载有效配置，验证新旧两代 worker 短暂并存、新请求直达新一代、旧连接完成后旧 worker 退出；注入非法配置，验证原配置与运行中 worker 零中断。
- **有界缓冲与异常收口。** 固定上游吐出速率并放慢下游读取，观察内存缓冲上限、背压停读或临时溢出处理，同时核对上游连接拒绝与超时的收敛状态码。
- **阶段恢复、过滤链与资源归零。** 验证 phase 让出与恢复、头部/体部过滤器输出顺序，以及请求结束或中途断开时内存池与文件描述符清理回调全部按逆序触发。

接下来进入 Day 15，先从控制面入口动手，把 `master`、`worker` 共享监听 socket、优雅退出和配置回滚用多进程实验跑通。 [Step 2 路线图](../ROADMAP.md#w3--nginx)
