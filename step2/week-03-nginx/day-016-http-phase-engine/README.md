---
day: "16"
week: 3
delivered_on: "2026-12-14"
title: "HTTP phase 与请求恢复"
tool: "NGINX release-1.28.0"
source:
  - "src/http/ngx_http_core_module.c: ngx_http_core_run_phases, ngx_http_core_generic_phase, ngx_http_core_find_config_phase, ngx_http_core_access_phase, ngx_http_core_post_access_phase, ngx_http_core_content_phase"
  - "src/http/ngx_http.c: ngx_http_init_phase_handlers"
  - "src/http/ngx_http_request.c: ngx_http_handler, ngx_http_finalize_request"
patterns:
  - "把 11 个 HTTP phase 编译为扁平数组与预计算 next 跳转索引，替代深层递归调用"
  - "单线程 Worker 内以 NGX_AGAIN 挂起在 phase_handler 游标上，让事件循环继续服务其他请求"
  - "异步回调通过 write_event_handler 从断点下标恢复，不重跑前置已完成的 phase"
  - "用 accessChecker + POST_ACCESS + access_code 统一收敛 satisfy all 与 satisfy any"
prerequisites:
  - "Week 03 导读"
  - "Day 08 从 TCP 回显追 Reactor"
  - "Day 15 Master、worker 与配置重载"
estimated_minutes: 105
primary_language: "C++20"
environment: "Linux / WSL2"
---

# Day 16 · HTTP phase 与请求恢复

> NGINX 的单进程 Worker 没有为每个请求配一条线程，而是把一次 HTTP 请求拆成 11 个可线性推进、可随时让出的 phase：任何模块需要等待限流定时器、子请求鉴权或磁盘/上游 I/O 时，只需记下断点游标 `phase_handler`、挂好异步回调并返回 `AGAIN`，待事件到达后原地从 `phase_handler` 恢复即可。

## 0. 工程问题与运行前预测

单线程事件驱动服务器在处理一条包含“规则改写 + 令牌限流等待 + 多重鉴权 + 静态/代理响应 + 访问日志”的请求流水线时，如果设计不当会立刻遇到三类经典故障：

1. **在模块内部同步 `sleep` 等待限流令牌或远端鉴权**：同一条 Worker 线程上的所有健康请求被同时堵死；
2. **异步回调到达后从流水线第 0 步重新跑一遍**：`realip` 或 `rewrite` 被重复执行两遍，导致 URI 二次拼接甚至陷入死循环；
3. **`satisfy any` 与 `satisfy all` 在代码里写死成硬分支**：前面 IP 黑名单刚返回 `403` 就立刻断连，后面的 Token 鉴权模块根本没机会放行，或者全部失败时漏执行 `LOG` 阶段。

今天通过 Linux `epoll` + `timerfd` + Phase 引擎实验，**画出 handler 让出执行和异步恢复的位置**，回答四个问题：

1. `ngx_http_core_run_phases` 如何把多层模块调用拍平成线性数组，并做到不递归就支持 `AGAIN` 挂起？
2. Handler 返回 `OK`、`DECLINED`、`AGAIN` 与 `403` 在通用 phase（如 `REWRITE`）与 `ACCESS` phase 里分别怎么驱动 `phase_handler`？
3. `POST_ACCESS` 阶段为什么独立存在？它如何用 `r->access_code` 收敛 `satisfy any`？
4. 异常提前 `finalize_request(403)` 时，怎样确保 `CONTENT` 被跳过而 `LOG` 只执行一次？

### 运行前预测

- **预测 1（不阻塞同线程健康请求）**：当请求 A 在 `PREACCESS` 遇到限流并返回 `AGAIN` 挂起 `80ms` 定时器后，同一线程随后进入的请求 B 会立刻跑完 `POST_READ -> ACCESS -> CONTENT -> LOG` 返回 `200 OK`；约 `80ms` 后定时器唤醒请求 A，它直接从停靠的 `phase_handler` 恢复，前置 `realip` 与 `rewrite_normalize` 的调用计数保持 `1`（不重放）。
- **预测 2（`satisfy all` vs `satisfy any`）**：在 `ip_allow=403` 且 `token_auth=OK` 时，`satisfy all` 在 `ip_allow` 当场终止（`token_auth` 调用数为 `0`）；而 `satisfy any` 记录 `access_code=403` 后继续尝试 `token_auth`，命中 `OK` 时直接跳越 `POST_ACCESS` 进入 `CONTENT`；只有两者都失败时才由 `POST_ACCESS` 终结并返回 `403`。
- **预测 3（`ph.next` 跳转与幂等日志）**：`REWRITE` 首 handler 返回 `OK` 时直接跳往 `ph.next` 跳过同相第二个 handler；异步鉴权恢复后拒绝返回 `403`，跳过 `CONTENT` 并保证即使外部误调第二次 `finalizeRequest` 也只记 `1` 次 `LOG`。

## 1. 架构设计：Phase 扁平引擎与异步让出/恢复位置

NGINX 在配置加载完成后把 11 个 phase 展开成连续的 `CompiledPhaseEntry` 数组（`LOG` 阶段挂在独立尾部路径上，无论正常结束还是异常终止都会收敛触发）：

```mermaid
flowchart TD
    R[请求进入 runPhases] --> L["循环读取 entries[req.phase_handler]"]
    L --> C{checker 判定结果}
    C -->|DECLINED: phase_handler++| L
    C -->|OK 通用/跳跃: phase_handler = entry.next| L
    C -->|AGAIN / DONE: 保持 phase_handler 不变| Y[控制权让出给 epoll 主循环]
    S[同线程其他请求 B 正常执行] --> E[epoll_wait 处理其它就绪 fd]
    Y --> E
    E -->|timerfd / 上游事件就绪| W[触发 req.write_event_handler]
    W --> R
    C -->|终结状态 200 / 403 / 404| F[finalizeRequest: 置 finalized 并单次执行 LOG]
```

关键字段与状态所有权：

| 字段 / 结构 | 所属层 | 变化时机 | 不变量 |
|---|---|---|---|
| `CompiledPhaseEntry::next` | `PhaseEngine` 编译期只读表 | `compile()` 阶段预计算每个阶段结束后应跳往的下一个非空阶段首下标 | 对 `ACCESS` 阶段，`next` 直接越过 `POST_ACCESS`，供 `satisfy any` 命中后直达后续阶段 |
| `HttpRequest::phase_handler` | 单条请求独占状态 | `DECLINED` 时 `+1`，阶段跳出时赋 `entry.next`，返回 `AGAIN` 时原地冻结 | 异步恢复时严格从冻结下标续跑，绝不重置为 `0` |
| `HttpRequest::access_code` | 单条请求独占状态 | `satisfy any` 首次拒绝时写入 `403`/`401`；任一 handler 返回 `OK` 时清零 | 仅由 `postAccessChecker` 读取并收敛终结 |
| `HttpRequest::write_event_handler` | 单条请求独占回调 | Handler 返回 `AGAIN` 前挂好恢复入口 | 就绪事件到达后唤醒状态机继续推进 `runPhases(*req)` |
| `HttpRequest::finalized` | 单条请求独占标志 | `finalizeRequest()` 首行检查并置位 | 确保 `LOG` 阶段全生命周期严格执行 `1` 次 |

## 2. 上游 NGINX 源码走读（`release-1.28.0`）

对应关系集中于以下三个上游核心文件：

1. **Phase 数组编译**：[`src/http/ngx_http.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http.c)
   - `ngx_http_init_phase_handlers()` 把各 HTTP 模块在配置期注册的动态数组展开成定长 `ngx_http_phase_handler_t` 线性数组，并为每一项绑定对应的 `checker` 与提前算好的 `next` 偏移量。
2. **Checker 分派与运行循环**：[`src/http/ngx_http_core_module.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_core_module.c)
   - `ngx_http_core_run_phases(ngx_http_request_t *r)` 就是一个简洁的 `while (ph[r->phase_handler].checker)` 循环：只要 checker 返回 `NGX_OK` 就继续取下一项；一旦某个 checker 返回 `NGX_AGAIN` / `NGX_DONE` / 终结状态，它立刻 `return` 把控制权还给事件循环，栈上不保留阻塞帧。
   - `ngx_http_core_generic_phase()` 约定模块返回 `NGX_OK` 时跳至 `ph->next`，返回 `NGX_DECLINED` 时按 `r->phase_handler++` 顺序下探同阶段下一个模块；`ngx_http_core_access_phase()` 与 `ngx_http_core_post_access_phase()` 联合实现 `NGX_HTTP_SATISFY_ALL` 与 `NGX_HTTP_SATISFY_ANY`；`ngx_http_core_content_phase()` 在内容处理器用尽仍 `NGX_DECLINED` 时返回 `404`。
3. **挂起恢复与请求终结**：[`src/http/ngx_http_request.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_request.c)
   - `ngx_http_handler()` 首次触发 `ngx_http_core_run_phases()`；当限流（如 `ngx_http_limit_req`）或子请求等待 I/O 挂起时，`r->write_event_handler` 会指向恢复驱动，事件就绪后再调 `ngx_http_core_run_phases()`。
   - 任何错误或完成状态都统一汇总至 `ngx_http_finalize_request()`，由 `ngx_http_free_request()` 在释放连接池前执行 `NGX_HTTP_LOG_PHASE`。

### 同步核对上游符号的检索命令

```bash
rg -n "ngx_http_core_run_phases|ngx_http_core_generic_phase|ngx_http_core_access_phase|ngx_http_core_content_phase" \
  src/http/ngx_http_core_module.c
rg -n "ngx_http_init_phase_handlers" src/http/ngx_http.c
rg -n "ngx_http_finalize_request|ngx_http_free_request" src/http/ngx_http_request.c
```

### 可迁移的 5 项工程手法

1. **表驱动编译期拓扑（Compile-time Phase Flattening）**：把“模块 -> 阶段 -> 跳转目标”在初始化时算好，运行时主循环只做整数下标递增或跳转，零虚表/树遍历开销。
2. **协程式状态下标保存（Explicit Resume Cursor）**：`phase_handler` 即轻量级程序计数器，返回 `AGAIN` 不需要额外栈协程内存即可随时挂起。
3. **把返回码语义与阶段规则放进 Checker**：模块自己只需返回 `OK`/`DECLINED`/`AGAIN`，由各阶段 Checker 决定 `OK` 是“跳过同阶段其余模块”还是“继续下一校验模块”。
4. **独立汇总节点（`POST_ACCESS` 汇流）**：当多个模块共同决定放行或拒接（`ANY` 模式）时，不在业务模块里互相耦合感知，而是靠共享字段 `access_code` + 汇流 checker 收敛。
5. **单次收敛终结（Idempotent Finalize + Single LOG）**：用 `finalized` 哨兵兜底，哪怕异步回调并发或多次失败上抛，审计日志也不会丢或重复打印。

### 不适用边界（反例）

- **高度动态、按单条请求即时拼装 DAG 拓扑的编排器**：NGINX phase 模型要求阶段顺序在配置编译期就固定下来；如果每条请求都要临时决定执行图（如无固定阶段顺序的规则引擎），扁平定长索引反而需要反复重建。
- **要求强同步线程局部变量的第三方同步 SDK**：如果必须调用只能同步阻塞的驱动且没有异步非阻塞替代，强行在 Worker 线程里等待会冻结整个 phase 引擎，必须外移到独立线程池。

## 3. 故障定位表与 PR 评审练习

### 第一断点定位表

| 故障现象 | 第一断点检查点 | 常见根因 | 修复方向 |
|---|---|---|---|
| 异步挂起恢复后，前面已经执行过的 `REWRITE` / `POST_READ` 又跑了一遍 | `HttpRequest::phase_handler` 与恢复回调 | 恢复入口没有直接调用 `runPhases()`，而是重新从处理新请求的函数从下标 `0` 启动 | 恢复入口必须直接复用保留了断点的 `phase_handler`，仅调用 `engine.runPhases(req)` |
| 限流/鉴权恢复后死循环在同一 handler 上打转 | `limit_req` / `async_auth` handler 状态机 | 定时器就绪回调忘记切换 `limit_state` 为 `kReady`，再次进来仍返回 `kAgain` | 唤醒回调必须先把请求私有等待态置为就绪或拒绝，再调 `write_event_handler` |
| `satisfy any` 下第一个 `403` 直接打断了后续成功鉴权 | `PhaseEngine::accessChecker()` | 没区分 `kAll` 和 `kAny`，收到 `403` 就立刻调了 `finalizeRequest(403)` | `kAny` 模式只记下首个 `access_code` 并 `phase_handler++`，把终判交给 `postAccessChecker` |
| 静态内容返回后日志没打，或异常 `403` 时日志被写了两次 | `PhaseEngine::finalizeRequest()` | 成功路径走 `LOG` 但错误提前返回时绕过了 `finalizeRequest`，或少了 `finalized` 守卫 | 所有退出出口一律经过 `finalizeRequest()`，并在首行用 `if (req.finalized) return;` 防重 |

### PR 变更评审练习

假设同事在写一个自定义 `genericChecker` 时提交了如下修改：

```cpp
if (res.rc == PhaseRc::kOk) {
    ++req.phase_handler; // 同一个 phase 内继续执行下一个 handler
    return CheckerAction::kContinue;
}
```

请指出这处改动带来的语义破坏：
- 在 NGINX 通用 phase（如 `REWRITE`、`PRECONTENT`）里，`OK` 代表**当前阶段已经有模块明确认领并处理完毕，立即跳到下一阶段（`req.phase_handler = entry.next`）**，而 `DECLINED` 才代表“我不管，顺延同阶段下一个模块（`++req.phase_handler`）”。把 `OK` 改成 `++req.phase_handler` 会导致重写跳转或独占前置处理失效，同阶段后续规则被误触发。

## 4. C++20 实验与实时验证

实验源码位于 [code/](code/)，无第三方库依赖：

- [CMakeLists.txt](code/CMakeLists.txt)：Linux 平台校验与 3 组 CTest 用例；
- [phase_types.hpp](code/phase_types.hpp)：11 个 HTTP Phase 枚举、`HandlerResult`、`SatisfyMode` 与 `HttpRequest` 请求上下文；
- [async_scheduler.hpp](code/async_scheduler.hpp) / [async_scheduler.cpp](code/async_scheduler.cpp)：基于 Linux `epoll` 与 `timerfd_create` 的单线程非阻塞事件调度器；
- [phase_engine.hpp](code/phase_engine.hpp) / [phase_engine.cpp](code/phase_engine.cpp)：编译扁平 phase 数组、预计算 `next` 跳跃索引、各类 Checker 及单次 `LOG` 终结；
- [phase_scenarios.hpp](code/phase_scenarios.hpp) / [phase_scenarios.cpp](code/phase_scenarios.cpp) / [main.cpp](code/main.cpp)：三组端到端验证场景。

### 在 Linux 或 WSL2 构建并运行测试

```bash
(
  set -euo pipefail
  build=$(mktemp -d /tmp/day016-build-XXXXXX)
  trap 'rm -rf -- "$build"' EXIT
  cmake -S step2/week-03-nginx/day-016-http-phase-engine/code -B "$build"
  cmake --build "$build" --parallel 4
  (cd "$build" && ctest --output-on-failure -V)
)
```

### 实测输出（WSL2 Ubuntu 20.04 / Linux 6.6.87 / GCC 9.4.0 / CMake 3.16.3）

在 WSL2 Ubuntu 20.04（`g++ 9.4.0`、`cmake 3.16.3`、`-Wall -Wextra`）下零警告编过并运行全部 3 项 CTest，实测输出如下：

```text
1: === Scenario 1: yield_and_resume ===
1: [worker] req-A yielded at phase=PREACCESS handler_idx=3 finalized=0
1: [worker] req-B finished immediately: status=200 body=served:/fast
1: [worker] timerfd fired=1 req-A resumed: status=200 body=served:/limited realip_calls=1
1: PASS: Scenario 1 verified non-blocking yield at PREACCESS and resume without replaying earlier phases.
1/3 Test #1: day016_yield_and_resume ..................   Passed    0.08 sec

2: === Scenario 2: satisfy_any_vs_all ===
2: [satisfy all] status=403 token_auth_calls=0 content_calls=0 log_calls=1
2: [satisfy any pass] status=200 post_access_calls=0 content_calls=1
2: [satisfy any deny] status=403 access_code=403 post_access_calls=1 log_calls=1
2: PASS: Scenario 2 verified satisfy_all short-circuit vs satisfy_any + POST_ACCESS convergence.
2/3 Test #2: day016_satisfy_any_vs_all ................   Passed    0.00 sec

3: === Scenario 3: rewrite_jump_and_error_finalize ===
3: [jump + async deny] fired=1 secondary_rewrite_calls=0 status=403 content_calls=0 log_calls=1
3: PASS: Scenario 3 verified generic phase ph.next jump, async ACCESS deny, and single LOG finalize.
3/3 Test #3: day016_rewrite_jump_and_error_finalize ...   Passed    0.05 sec

100% tests passed, 0 tests failed out of 3
```

对照运行结果与运行前预测：
- **Scenario 1**：`req-A` 在 `handler_idx=3`（`PREACCESS`）停住后，同线程的 `req-B` 立即跑通 `200 OK`；约 `80ms` 后 `timerfd` 唤醒 `req-A` 回到 `200 OK`，`realip_calls=1` 证明前置阶段未重跑。
- **Scenario 2**：`satisfy all` 在首个拒绝处立刻 `403`（`token_auth_calls=0`）；`satisfy any` 通过后 `post_access_calls=0` 直达 `CONTENT`，全拒时 `post_access_calls=1` 收敛为 `403`。
- **Scenario 3**：`rewrite_redirect` 返回 `OK` 后 `secondary_rewrite_calls=0`；异步鉴权拒接并重调 `finalizeRequest(500)` 后 `log_calls` 仍保持 `1`。

*(注：本实验已完整验证于 WSL2 Linux x86_64 环境，未在原生 macOS `kqueue` 或 Windows 下编译运行。)*

## 5. 迁移检查表

- **接口与生命周期**：每个可异步让出的阶段是否都有明确的挂起码（`AGAIN`）与挂起前绑定恢复回调？
- **测试覆盖**：是否覆盖“先让出 -> 其他请求先完结 -> 再从断点恢复”、“`satisfy any`/`all` 交叉路径”与“多次 `finalize` 幂等”？
- **可观测性**：能否按请求打印当前所处 `phase` 名字、停靠的 `phase_handler` 索引与每阶段 `trace` 耗时？

## 6. 练习与自测

- **基础题**：在 Scenario 1 中把 `rewrite_normalize` 返回值改成让请求 B 也经历 `/old-path -> /new-path`，并在输出里打印两个请求的完整 `trace` 列表核对每步 `action`。
- **进阶题**：模拟 NGINX 的 `POST_REWRITE` 内部重定向循环检测（`uri_changes` 计数器上限 10 次）：当 `REWRITE` 把 URI 改写并再次跳回 `FIND_CONFIG` 超过上限时，在 `POST_REWRITE` 截断并统一 `finalizeRequest(500)`。
- **挑战题**：参考 NGINX 子请求模式，给 `CONTENT` 阶段增加一个异步代理/子请求等待流程：首轮进入返回 `AGAIN` 挂载 `timerfd`，期间允许多个已挂载请求交错唤醒并最终按完成顺序写回结果。

<details>
<summary>自测题与答案（点击展开）</summary>

1. **为什么 `ACCESS` 阶段预计算的 `next` 索引必须跳过 `POST_ACCESS`，而不能直接指向 `POST_ACCESS`？**
   > 在 `satisfy any` 模式下，只要有一个 `ACCESS` handler 返回 `OK` 就说明放行条件已经满足；此时哪怕先前有其他 `ACCESS` handler 写下了非零的 `r->access_code`，也会先清零再直接通过 `entry.next` 越过 `POST_ACCESS` 进入 `PRECONTENT`/`CONTENT`。而只有在没有任何 handler 返回 `OK`、按 `phase_handler++` 走完所有 `ACCESS` handler 自然滑落到 `POST_ACCESS` 时，才需要 `postAccessChecker` 读取 `r->access_code` 进行统一拒绝。
2. **如果把某个需要访问远端鉴权中心（耗时 50ms）的模块写进了通用同步回调而不是挂起让出，会对同 Worker 内的静态文件响应 P99 产生什么后果？**
   > 同一 Worker 进程只有一个主事件循环线程，50ms 同步阻塞期间该进程内的其余成千上万个已建立连接全部无法被 `epoll_wait` 分派，哪怕是 `100us` 能返还的内存静态小文件请求也会被连坐拉高至少 `50ms` 延迟。
3. **为什么 `finalizeRequest` 必须对重复调用做幂等保护？**
   > 异步连接可能同时挂载了读超时定时器、下游断开通知以及上游错误回调；当两个事件在同一个 `epoll_wait` 批次里先后触发时，若不加 `if (req.finalized) return;` 守卫，就会出现日志重复落盘、统计重复扣减甚至内存二次释放。

</details>

## 7. 模式卡片与下节预告

- **模式名称**：Flat Phase Table with Cursor Resume（扁平阶段表与游标恢复）
- **核心不变量**：`phase_handler` 只在当前阶段显式推进或跳转时前移；返回 `AGAIN` 冻结游标让出 CPU，恢复时从原游标续跑且日志阶段仅终结一次。
- **下节预告 · Day 17**：[请求内存池与清理](../../ROADMAP.md#w3--nginx)——把每条 HTTP 请求生命周期里产生的小碎块内存、大块响应缓冲以及临时文件/FD 收归单个 `RequestPool`，验证先 `cleanup` 后释放内存的不变量与 `reset` 误区。
