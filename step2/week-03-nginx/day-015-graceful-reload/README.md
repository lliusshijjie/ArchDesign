---
day: "15"
week: 3
delivered_on: "2026-12-11"
title: "Master、worker 与配置重载"
tool: "NGINX release-1.28.0"
source:
  - "src/os/unix/ngx_process_cycle.c: ngx_master_process_cycle, ngx_start_worker_processes, ngx_signal_worker_processes, ngx_worker_process_cycle, ngx_worker_process_exit"
  - "src/os/unix/ngx_channel.c: ngx_write_channel, ngx_read_channel"
  - "src/core/ngx_cycle.c: ngx_init_cycle"
  - "src/core/ngx_connection.c: ngx_close_listening_sockets"
patterns:
  - "先由 Master 校验并构造完整新配置，失败则原地回滚而不惊动在线 Worker"
  - "新旧两代 Worker 共享同一组监听 Socket，就绪后再向旧代发优雅退出命令"
  - "旧代 Worker 收到退出命令后立刻摘除并关闭监听 fd，排空存量连接后自毁"
  - "为排空阶段设定 worker_shutdown_timeout 硬上限，避免慢客户端永久钉死旧世代"
prerequisites:
  - "Week 03 导读"
  - "Day 08 从 TCP 回显追 Reactor"
  - "Day 13 半关闭与连接生命周期"
estimated_minutes: 105
primary_language: "C++20"
environment: "Linux / WSL2"
---

# Day 15 · Master、worker 与配置重载

> NGINX 的零中断配置重载依赖严格的世代切换协议：Master 进程持有共享监听 socket 与配置校验权，先验新配置再拉起新一代 Worker 并确认就绪，随后才向老一代发送优雅退出指令；老 Worker 立刻关闭自己的监听 fd 以拒接新连接，继续跑完手里的高耗时请求直至连接归零或触发 `worker_shutdown_timeout`。

## 0. 工程问题与运行前预测

长寿命反向代理在生产环境更新路由或限流配置时，若用“先 `kill` 旧进程、再重新 `bind` 并启动新进程”的粗暴重启方式，上线后立刻会出现三类事故：

1. **正在传输的长响应被腰斩**：客户端下载了 80% 的大文件或正在等待长耗时上游返回，进程被强杀导致连接直接 `RST`；
2. **错误配置直接打挂现网**：配置文件少写了一个分号或参数越界，旧进程已经停掉、新进程启动失败，端口瞬间出现真空期；
3. **老一代 Worker 永久滞留**：某个异常客户端只发了一半请求就再也不收发字节，老世代 Worker 一等就是几天，反复 reload 后内存被多代僵尸/滞留 Worker 耗尽。

今天通过多进程 C++20 实验同时观察**慢请求、新请求与两代 Worker**，回答四个核心问题：

1. 为什么旧一代 Worker 必须等新一代 Worker 完成启动并开始 `epoll_wait` 后，才收到优雅退出命令？
2. 收到退出命令后，旧 Worker 靠什么机制保证“新连接 100% 落到新一代，但旧连接一个都不丢”？
3. 如果新配置文件里出现非法指令，Master 在哪个阶段拦截它，为什么不会波及已经在跑的旧 Worker？
4. 若慢客户端在 reload 后迟迟不结束，如何既保护正常慢请求又防止旧世代无限驻留？

### 运行前预测

- **预测 1（双代并行期）**：在慢请求尚未结束时触发合法 reload，系统里会同时存在 `gen=1`（只剩存量连接、已关监听 fd）和 `gen=2`（已挂监听 fd）两代 Worker 进程，新进来的 `/fast` 请求只会命中 `gen=2`，慢请求最终由 `gen=1` 回复完成并触发 `gen=1` 干净退出。
- **预测 2（坏配置零扰动）**：注入非法配置参数时，`loadAndValidate()` 在 `fork` 新 Worker 之前就返回失败，原有 `gen=1` PID 保持不变，业务请求不中断。
- **预测 3（超时收口与崩溃拉起）**：当慢请求耗时远大于 `worker_shutdown_timeout_ms` 时，旧 Worker 到点强制关闭残余连接并退出；而当活跃 Worker 被 `SIGKILL` 杀掉时，Master 通过 `waitpid` 回收并立刻在当前世代补拉新 Worker。

## 1. 架构设计：进程世代切换与文件描述符归属

NGINX 将**控制面**（Master）和**数据面**（Worker）放在不同进程中，利用 Unix `fork()` 继承监听 socket 文件描述符的特性，让多代 Worker 天然共享同一个内核接受队列，而不需要重新 `bind` 端口。

```mermaid
sequenceDiagram
    participant C1 as 慢请求客户端
    participant M as Master 进程
    participant W1 as Worker Gen1 (PID1)
    participant W2 as Worker Gen2 (PID2)
    participant C2 as 新请求客户端

    Note over M,W1: 共享同一 listen_fd，Gen1 正常受理请求
    C1->>W1: GET /slow 300
    W1-->>C1: ACCEPTED gen=1 config=v1

    Note over M: 收到重载请求，先校验新配置 v2
    M->>W2: fork() 继承 listen_fd，启动 epoll
    W2-->>M: ready_pipe 写入 'R'（已开始监听）
    M->>W1: socketpair 发送 CMD_QUIT
    W1->>W1: epoll DEL + close(listen_fd)，置 exiting=true
    W1-->>M: 回传 kAckExiting（active_conns=1）

    C2->>W2: GET /fast（listen_fd 仅 Gen2 持有）
    W2-->>C2: OK gen=2 config=v2

    Note over W1: 300ms 到期，完成慢请求回写
    W1-->>C1: DONE gen=1 config=v1
    W1->>W1: active_conns==0，exit(0)
    M->>W1: waitpid() 回收退出状态并关闭控制通道
```

关键资源的所有权和生命周期边界如下：

| 资源 | 持有者 | 何时创建 / 继承 | 何时关闭 / 销毁 | 核心不变量 |
|---|---|---|---|---|
| `listen_fd` | Master + 非退出 Worker | 启动时 Master 创建并 `listen()`，`fork()` 继承给子进程 | 老 Worker 收到 `CMD_QUIT` 时立刻关闭自身副本；Master 仅在全停时关闭 | 全程至少有一个就绪的监听持有者，端口不出现真空期 |
| `channel[0/1]`（`socketpair`） | Master 持 `[0]`，对应 Worker 持 `[1]` | 每次 `fork()` 新 Worker 前成对创建 | Worker 退出且 Master `waitpid` 回收时成对关闭 | 子进程只保留自己的 `[1]`，禁止继承兄长 Worker 的通道 fd |
| `active_conns_` | 各自 Worker 独占 | Worker `accept4()` 后接入自身 `epoll` | 请求完成、客户端断开或触发 `worker_shutdown_timeout` | 进程隔离，单 Worker 内存与连接绝不跨代转移 |
| `active_config_` | Master + Worker 只读快照 | Master `loadAndValidate()` 通过后生成并传给新 Worker | 新世代全面接管、老世代全部被回收 | 坏配置绝不覆盖运行中世代 |

## 2. 上游 NGINX 源码走读（`release-1.28.0`）

把实验机制映射回 NGINX 上游 C 源码，主线集中在四个文件：

1. **Master 循环与世代命令分发**：[`src/os/unix/ngx_process_cycle.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/os/unix/ngx_process_cycle.c)
   - `ngx_master_process_cycle()` 使用 `sigsuspend()` 阻塞等待信号标志位（`ngx_reconfigure` 对应 `SIGHUP`、`ngx_quit` 对应 `SIGQUIT`、`ngx_reap` 对应 `SIGCHLD`）。
   - 收到重载信号后，Master 先调用 [`ngx_init_cycle()`](https://github.com/nginx/nginx/blob/release-1.28.0/src/core/ngx_cycle.c) 解析新配置文件、打开新日志并复用/补齐监听 socket；若新 `cycle` 初始化失败，Master 直接释放失败的临时资源并沿用旧 `cycle`，现网 Worker 毫无感知。
   - 新配置通过后，`ngx_start_worker_processes()` 通过 `ngx_spawn_process()` 拉起新一代 Worker，同时通过 `ngx_pass_open_channel()` 同步进程槽位信息；然后才调用 `ngx_signal_worker_processes(cycle, ngx_signal_value(NGX_SHUTDOWN_SIGNAL))` 向老一代发送优雅退出信号（或通道消息）。
2. **控制通道封装**：[`src/os/unix/ngx_channel.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/os/unix/ngx_channel.c)
   - `ngx_write_channel()` 与 `ngx_read_channel()` 基于 Unix 域 `socketpair` 传输固定结构体 `ngx_channel_t`，用于在 Master 与 Worker 之间传递 `NGX_CMD_QUIT`、`NGX_CMD_TERMINATE`、`NGX_CMD_OPEN_CHANNEL` 等控制消息（还可借助 `SCM_RIGHTS` 传递文件描述符）。
3. **Worker 排空与监听摘除**：[`src/core/ngx_connection.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/core/ngx_connection.c) 与 `ngx_worker_process_cycle()`
   - Worker 收到 `NGX_CMD_QUIT` 或 `SIGQUIT` 后将 `ngx_exiting = 1`，首先调用 `ngx_close_listening_sockets(cycle)` 将所有监听事件从 `epoll` 中摘除并关闭监听 fd；如果配置了 `worker_shutdown_timeout`，还会挂载一个定时器在超时到达后清理所有非活跃及超期连接。
   - 随后每轮事件循环末尾判断存量连接是否已经全部关闭并释放（含空闲 keepalive 连接），一旦清零，调用 `ngx_worker_process_exit()` 清理进程池并退出。

### 同步核对上游符号的检索命令

在 Week 03 导读提供的临时克隆目录中，可直接执行如下检索：

```bash
rg -n "ngx_master_process_cycle|ngx_start_worker_processes|ngx_signal_worker_processes" \
  src/os/unix/ngx_process_cycle.c
rg -n "ngx_close_listening_sockets" src/core/ngx_connection.c src/os/unix/ngx_process_cycle.c
rg -n "ngx_write_channel|ngx_read_channel" src/os/unix/ngx_channel.c
```

### 可迁移的 5 项工程手法

1. **先备胎、后就绪、再退役**：先完成新实例创建与就绪握手（实验里用 `ready_pipe` 同步 `'R'` 字节），最后才命令旧实例进入 `exiting`，消除端口拒绝窗口。
2. **监听权立即剥离，数据连接温和排空**：`CMD_QUIT` 第一动作是 `epoll_ctl(DEL)` + `close(listen_fd)`，确保内核不再把新 `SYN` 放进老 Worker。
3. **两阶段配置提交（Load/Validate -> Commit）**：所有配置解析、范围校验与资源准备都在替换运行态前完成，失败即原地回退。
4. **不可逃逸的排空上限**：`worker_shutdown_timeout_ms` 把“优雅等待”从无界变成有界，防止长连接或恶意的半开连接耗尽多代进程预算。
5. **父进程无遗漏回收与防串台关闭**：`fork()` 后子进程必须关闭兄弟进程的管道/通道 fd 副本；父进程集中 `waitpid(-1, ..., WNOHANG)` 回收已退出旧代，或拉起意外崩溃的活跃代。

### 不适用边界（反例）

- **单连接长状态无法跨进程共享的本地内存服务**：例如连接间需要在本地堆内存里频繁互相读写同步状态的有状态游戏服，多进程平滑重载会把连接分散在两代独立地址空间中；这类服务更适合同一进程内多线程原子替换只读配置快照（RCU / `shared_ptr` 切换）。
- **无 `fork` 或极轻量短连接场景**：进程级隔离需要维护多代内存峰值（最多短暂 2x Worker RSS），内存受限的嵌入式环境往往不具备多代并行冗余。

## 3. 故障定位表与 PR 评审练习

### 第一断点定位表

| 故障现象 | 第一断点检查点 | 常见根因 | 修复方向 |
|---|---|---|---|
| Reload 后少数新请求依然打到旧配置 Worker | `WorkerProcess::handleChannelReadable()` | 旧 Worker 收到 `CMD_QUIT` 时只设了 `exiting_ = true` 标志，却忘了先 `epoll_ctl(DEL)` 并 `close(listen_fd)` | 在置 `exiting_` 前同步摘除并关闭 `listen_fd`，再向 Master 回传 `kAckExiting` |
| Reload 期间偶发几毫秒 `Connection Refused` | `MasterController::reload()` | 先向旧 Worker 发了 `CMD_QUIT`，之后才 `fork()` 新 Worker 或没等新 Worker 进 `epoll_wait` | 先等新世代写完 `ready_pipe` 就绪字节，再停旧世代 |
| 旧 Worker 明明只有一个连接卡住，但永远不退 | `WorkerProcess::computePollTimeoutMs()` | 只算了连接自身业务定时器，忘了把 `shutdown_deadline_` 纳入 `epoll_wait` 超时上限 | `epoll_wait` 超时取所有业务期限与 `shutdown_deadline_` 的最小值 |
| 多次 Reload 后 `ps` 看到大量 `<defunct>` 僵尸进程 | `MasterController::reapAndSupervise()` | 没在周期检查或 `SIGCHLD` 后循环调用 `waitpid(-1, &status, WNOHANG)` | 每次回收都循环至返回 `0` 或 `-1(ECHILD)`，并关闭对应 `master_channel_fd` |

### PR 变更评审练习

假设同事提交了如下重载改动片段：

```cpp
bool MasterController::reload(const std::string& new_config_path) {
    for (auto& rec : workers_) {
        sendQuit(rec); // ① 先通知旧 Worker 优雅退出
    }
    const auto cfg = ConfigStore::loadAndValidate(new_config_path); // ② 再校验新配置
    if (!cfg.ok) {
        return false;
    }
    return spawnGeneration(cfg.config); // ③ 最后拉起新世代
}
```

请指出这段 PR 中隐含的两个严重缺陷：
1. **坏配置直接制造现网中断**：如果 `new_config_path` 校验失败（②），第 ① 步已经把所有在线 Worker 置为退出并关闭了 `listen_fd`，进程将直接无人监听；
2. **端口监听真空与 `epoll_wait` 盲区**：即使配置正确，在 ① 与 ③ 的时间窗口里全系统没有任何 Worker 在 `accept`，高并发下客户端会在内核 backlog 之外遭遇连接重置或排队超时。

## 4. C++20 多进程实验与实时验证

实验代码全部位于 [code/](code/)，无任何第三方库依赖（仅用标准 Linux `fork`、`epoll`、`socketpair`、`pipe2`、`waitpid` 和 C++20 STL）：

- [CMakeLists.txt](code/CMakeLists.txt)：Linux 平台约束与 3 个独立的 `ctest` 多进程验证用例；
- [config_store.hpp](code/config_store.hpp) / [config_store.cpp](code/config_store.cpp)：配置解析与合法性校验（在 `fork` 前拦截非法 `worker_processes`、超时时间与未知指令）；
- [control_channel.hpp](code/control_channel.hpp)：非阻塞设置、完整发送以及 Master/Worker 之间 `AF_UNIX SOCK_DGRAM` 控制报文封装；
- [worker_process.hpp](code/worker_process.hpp) / [worker_process.cpp](code/worker_process.cpp)：Worker `epoll` 主循环、`/fast` 与 `/slow <ms>` 请求处理、`CMD_QUIT` 摘除监听 socket 与 `worker_shutdown_timeout` 收口；
- [master_controller.hpp](code/master_controller.hpp) / [master_controller.cpp](code/master_controller.cpp)：共享监听 socket 绑定、世代启动、配置回滚、`ready_pipe` 握手、`kAckExiting` 等待、僵尸回收与 `SIGKILL` 崩溃补拉；
- [reload_scenarios.hpp](code/reload_scenarios.hpp) / [reload_scenarios.cpp](code/reload_scenarios.cpp) / [main.cpp](code/main.cpp)：三组端到端多进程场景编排与 CLI 入口。

### 在 Linux 或 WSL2 构建并运行测试

所有构建和产物均放在系统 `/tmp` 临时目录中，退出后自动清理，不污染仓库目录：

```bash
(
  set -euo pipefail
  build=$(mktemp -d /tmp/day015-build-XXXXXX)
  trap 'rm -rf -- "$build"' EXIT
  cmake -S step2/week-03-nginx/day-015-graceful-reload/code -B "$build"
  cmake --build "$build" --parallel 4
  (cd "$build" && ctest --output-on-failure -V)
)
```

### 实测输出（WSL2 Ubuntu 20.04 / Linux 6.6.87 / GCC 9.4.0 / CMake 3.16.3）

在 WSL2 Ubuntu 20.04（`g++ 9.4.0`、`cmake 3.16.3`、`-Wall -Wextra`）下零警告编过并运行全部 3 项 CTest，实测输出如下：

```text
1: === Scenario 1: graceful_reload_two_generations ===
1: [master] bound 127.0.0.1:37357 config=v1
1: [worker gen=1 pid=1460 config=v1] started and polling listen_fd
1: [client slow] ACCEPTED gen=1 pid=1460 config=v1
1: [master] spawning generation=2 config=v2
1: [worker gen=2 pid=1461 config=v2] started and polling listen_fd
1: [worker gen=1 pid=1460] CMD_QUIT received: closed listen_fd, active_conns=1
1: [overlap] gen1_pid=1460 (exiting=1) gen2_pid=1461 (active=1)
1: [client fast #0] OK gen=2 pid=1461 config=v2 path=/fast
1: [client fast #1] OK gen=2 pid=1461 config=v2 path=/fast
1: [client fast #2] OK gen=2 pid=1461 config=v2 path=/fast
1: [worker gen=1 pid=1460] all in-flight requests drained, exiting cleanly
1: [client slow] DONE gen=1 pid=1460 config=v1
1: [master] reaped drained worker gen=1 pid=1460
1: PASS: Scenario 1 verified two-generation overlap, new->gen2 routing, slow->gen1 completion, and clean drain.
1: [master] reaped stopped worker gen=2 pid=1461
1/3 Test #1: day015_graceful_reload_two_generations ...   Passed    0.33 sec

2: === Scenario 2: invalid_config_rollback ===
2: [master] bound 127.0.0.1:34195 config=v1
2: [worker gen=1 pid=1463 config=v1] started and polling listen_fd
2: [before invalid reload] OK gen=1 pid=1463 config=v1 path=/fast
2: [master] reload rejected (worker_processes must be an integer in [1, 16]), keeping generation=1 config=v1
2: [after rejected reload] OK gen=1 pid=1463 config=v1 path=/fast
2: PASS: Scenario 2 verified invalid config rejection with zero worker churn.
2: [master] reaped stopped worker gen=1 pid=1463
2/3 Test #2: day015_invalid_config_rollback ...........   Passed    0.02 sec

3: === Scenario 3: timeout_and_crash_respawn ===
3: [master] bound 127.0.0.1:44789 config=v1
3: [worker gen=1 pid=1465 config=v1] started and polling listen_fd
3: [stuck slow client] ACCEPTED gen=1 pid=1465 config=v1
3: [master] spawning generation=2 config=v2
3: [worker gen=1 pid=1465] CMD_QUIT received: closed listen_fd, active_conns=1
3: [worker gen=2 pid=1466 config=v2] started and polling listen_fd
3: [new fast client] OK gen=2 pid=1466 config=v2 path=/fast
3: [worker gen=1 pid=1465] worker_shutdown_timeout reached with 1 active connections, closing remaining sockets
3: [master] reaped drained worker gen=1 pid=1465
3: [stuck slow client] observed EOF after worker_shutdown_timeout_ms=150
3: [master] active worker gen=2 pid=1466 exited unexpectedly
3: [master] respawning replacement worker on generation=2
3: [worker gen=2 pid=1467 config=v2] started and polling listen_fd
3: [after SIGKILL respawn] OK gen=2 pid=1467 config=v2 path=/fast
3: PASS: Scenario 3 verified worker_shutdown_timeout forced drain and crash respawn.
3: [master] reaped stopped worker gen=2 pid=1467
3/3 Test #3: day015_timeout_and_crash_respawn .........   Passed    0.18 sec

100% tests passed, 0 tests failed out of 3
```

对照运行结果与运行前预测：
- **Scenario 1**：`gen=1 (pid=1460)` 承接 `GET /slow 300` 后触发重载；`gen=2 (pid=1461)` 率先完成监听就绪，随后 `pid=1460` 收到 `CMD_QUIT` 立刻关掉监听 fd 并进入排空。并行期内 3 条 `/fast` 请求全部命中 `gen=2 config=v2`，300ms 到期后慢请求照常从 `pid=1460` 拿到 `DONE gen=1 config=v1`，随后 `pid=1460` 退出并被 Master 回收。
- **Scenario 2**：非法配置（`worker_processes = 0`）在校验阶段即被驳回，`gen=1 pid=1463` 纹丝不动。
- **Scenario 3**：5 秒卡死请求在 `worker_shutdown_timeout_ms=150` 到期时被强制关断并让老代退出；随后直接向活跃 `pid=1466` 发送 `SIGKILL`，Master 立即在 `gen=2` 补拉出 `pid=1467` 恢复服务。

*(注：本实验已完整验证于 WSL2 Linux x86_64 环境，未在原生 macOS `kqueue` 或 Windows 原生进程模型下运行。)*

## 5. 迁移检查表

- **接口与生命周期**：配置重载接口是否先完成静态与依赖校验再触发进程变更？子进程关闭监听 socket 后，是否向控制面确认了退场就绪？
- **测试覆盖**：是否至少覆盖“存量慢请求跨越 reload 完成”“非法配置原地保留旧世代”“排空超时强制断开”以及“活跃 Worker 意外退出自动拉起”四类边界？
- **可观测性**：指标或日志中能否按 `generation` 与 `pid` 分别区分当前活跃 Worker 数、正在排空的旧代数量、重载失败次数和崩溃拉起次数？

## 6. 练习与自测

- **基础题**：修改 Scenario 1 把 `worker_processes` 改为 `2`，重跑测试并观察同一世代内两个 Worker 共享 `listen_fd` 时，连续 3 条 `/fast` 请求会由哪些 PID 分别处理；注意查看各自关闭多余 `channel[0]` 时的 fd 清理。
- **进阶题**：给实验增加一个“连续两次快速重载（`v1 -> v2 -> v3`）”场景：当 `gen=1` 还在处理 400ms 慢请求时连续触发 `v2` 与 `v3` 重载，验证 `gen=1`、`gen=2`、`gen=3` 协调排空且新请求直接命中 `gen=3`。
- **挑战题**：参考 NGINX 的空闲 keepalive 连接处理，给协议加上 `keep-alive` 长连接（单连接连续发多个请求）：当 Worker 进入 `exiting_` 状态时，若连接处于空闲等待下一个请求（没有未写完的响应），允许它立刻被关闭；若请求正在半途中，则等到本条响应发完后再断开。

<details>
<summary>自测题与答案（点击展开）</summary>

1. **为什么父进程向旧 Worker 发送 `CMD_QUIT` 前，一定要先通过某种握手（本实验用 `ready_pipe`）确认新 Worker 已完成初始化？**
   > 否则可能出现旧 Worker 刚关闭自己的 `listen_fd`，而新 Worker 还没进入 `epoll_wait`（甚至还没初始化完模块或启动失败），导致端口在毫秒级窗口内没有任何进程维护 accept。
2. **为什么每个 Worker 在 `fork()` 之后都各自创建独立 `epoll_fd`，而不能由 Master 提前建好一个 `epoll_fd` 让所有 Worker 共享？**
   > 在 Linux 中，多个进程共用同一个内核 `epoll` 实例会导致状态机与事件唤醒严重耦合，某个 Worker 把连接加入全局 `epoll` 后，另一个 Worker 也可能被同一个连接的可读事件唤醒并发访问；正确做法是仅共享 `listen_fd`，每个 Worker 创建私有的 `epoll_fd` 各自接管自己 `accept` 来的客户端连接。
3. **`worker_shutdown_timeout` 为什么既是保护也是权衡？**
   > 它防止极少数僵尸/慢速长连接在频繁发布时导致几代老 Worker 一直不退出、把系统内存和 fd 配额吃光；代价是超过该时限仍未完成的长请求或下载会被服务端主动断开。

</details>

## 7. 模式卡片与下节预告

- **模式名称**：Two-Generation Shared-Listener Graceful Reload（双代共享监听优雅重载）
- **核心不变量**：校验前置不破坏旧代；新代就绪后才令旧代停接新连接；旧代排空受限于明确超时上限。
- **下节预告 · Day 16**：[HTTP phase 与请求恢复](../../ROADMAP.md#w3--nginx)——进入单个 Worker 内部，拆解 NGINX 如何把一条 HTTP 请求拆成 11 个可挂起、可恢复的 phase，而不是用同步阻塞把整个 Worker 线程卡死。
