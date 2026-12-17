---
day: "23"
week: 4
delivered_on: "2026-12-17"
title: "双向流与 callback reactor"
tool: "gRPC v1.72.0"
source:
  - "include/grpcpp/support/client_callback.h: ClientBidiReactor, StartCall, AddHold, RemoveHold, StartRead, StartWrite, StartWritesDone, OnDone"
  - "include/grpcpp/support/server_callback.h: ServerBidiReactor, StartRead, StartWrite, Finish, OnCancel, OnDone"
  - "include/grpcpp/impl/call_op_set.h: CallOpSet, CallOpSendMessage, CallOpRecvMessage"
  - "src/core/lib/surface/call.cc: grpc_call_start_batch"
patterns:
  - "每次 StartRead/StartWrite 把消息缓冲区的所有权借给运行时，直到 OnReadDone/OnWriteDone 交还后才允许再次读写或修改"
  - "同一方向严格单飞（in-flight <= 1）：应用层必须用独立写队列配合 OnWriteDone 串联后续 StartWrite"
  - "客户端用 AddHold/RemoveHold 把外部异步生产线程的生命周期纳入 OnDone 门禁，阻止服务端 Finish 后提前触发 OnDone"
  - "OnDone 是绝对终态屏障：只有所有进行中操作归零且 holds 归零后才触发一次，服务端通常在此执行 delete this"
prerequisites:
  - "Week 04 导读"
  - "Day 22 Proto 接口与消息成帧"
estimated_minutes: 110
primary_language: "C++20"
environment: "Linux / WSL2"
---

# Day 23 · 双向流与 callback reactor

> gRPC C++ 的 `Callback` 双向流表面把“一次异步 I/O 调用”变成了一份严格的**缓冲区所有权租借契约**：调用 `StartRead(&msg)` 或 `StartWrite(&msg)` 时，缓冲区所有权从应用侧移交运行时，在 `OnReadDone` / `OnWriteDone` 交还之前，应用既不能在同一方向发起第二次操作，也不能修改缓冲区；全流只有等服务端 `Finish()`、双方在途操作归零且客户端所有 `AddHold()` 全部 `RemoveHold()` 之后，才允许触发 `OnDone` 做最后清理（如 `delete this`）。

## 0. 工程问题与运行前预测

刚把阻塞式 `Stream->Read/Write` 迁移到 gRPC C++ `Callback` 双向流（`ClientBidiReactor` / `ServerBidiReactor`）的工程团队，上线压测往往会连续踩中三颗定时炸弹：

1. **同一方向连发两次 `StartWrite`，或者把元素存进 `std::vector` 后继续 `push_back`**：在上一条的 `OnWriteDone` 还没回调之前发第二条 `StartWrite`，不仅违反 gRPC 单写通道契约，如果队列用的是 `std::vector` 还会因扩容让正在被运行时读取的 `const Request*` 指针瞬间变成悬空指针；
2. **刚调用完 `Finish()` 或 `StartWritesDone()` 就销毁 Reactor 或释放缓冲**：`Finish()` 只是提交终结意图，此时可能还有已经派发出去的 `OnReadDone` 回调或 `OnCancel` 正在线程池队列里执行，提前析构必然造成 `Use-After-Free`；
3. **外部生产线程忘记调用 `AddHold()`（或调用了忘记 `RemoveHold()`）**：服务端在收到首包时就立刻返回 `PERMISSION_DENIED` 并完成调用，如果没加 `AddHold()`，`OnDone` 会抢在外部异步生产线程写入前提前触发并把对象删掉；反过来加了 `AddHold()` 却漏掉一条错误分支的 `RemoveHold()`，则会导致 `OnDone` 永远不触发、连接对象永久泄漏。

今天通过多线程回调执行器与所有权追踪实验，**从 `StartRead` 追到 `OnDone` 并标记消息所有权**，回答四个问题：

1. 在 1-to-2 全双工流控回显里，读写两条线如何各自推进互不阻塞，每条消息缓冲区经历了哪两次所有权交接？
2. 为什么每条流的读方向与写方向分别最多只允许 1 个在途操作（`max_concurrent_reads == 1`、`max_concurrent_writes == 1`），需要连续发送多条消息时队列该放在哪里？
3. 客户端 `AddHold()` 为什么必须在 `StartCall()` 之前调用？当服务端早已 `Finish()` 时，`AddHold()` 如何挡住 `OnDone` 直到 `RemoveHold()`？
4. 中途触发 `TryCancel()` 时，`OnCancel()`、`OnReadDone(false)`、`Finish()` 与 `OnDone()` 的收口门槛分别是什么？

### 运行前预测

- **预测 1（全双工所有权交接与单飞上限）**：客户端向 `FanoutEchoServerReactor` 发送 3 条请求、服务端每收到 1 条回吐 2 条（共 6 条）。即使读写并发交错运行，追踪器记录的每侧并发读/并发写水位严格为 `1`，全部 `APP -> RUNTIME_READ/WRITE -> APP` 成对闭环，且 `OnDone` 之后零业务回调、`delete this` 干净执行。
- **预测 2（`AddHold` 门禁与泄漏探针）**：客户端先 `AddHold()` 再 `StartCall()`，外部生产线程睡 60ms 才调 `RemoveHold()`；服务端在第 ~5ms 就调 `Finish(PERMISSION_DENIED)`。在第 35ms 观测时，虽然 `server_finished == 1` 但 `holds == 1`，`client_on_done` 仍为 `0`；直到 60ms 释放 `RemoveHold()` 后 `OnDone(PERMISSION_DENIED)` 才立即触发。若不释放 `RemoveHold()`，`waitForDone(40ms)` 会超时卡在 `holds == 1`。
- **预测 3（三类违规拦截与取消收敛）**：连续两次 `StartWrite`、`StartWritesDone` 后继续 `StartWrite`、以及在 `RUNTIME_WRITE` 借用期内原地改写消息都会被运行时当场记为违规拦截；流中途 `TryCancel()` 会触发服务端 `OnCancel()`、唤醒挂起的读（`ok=0`）并按屏障完成双向 `OnDone` 清理。

## 1. 架构设计：所有权流转、操作计数与 `OnDone` 屏障

```mermaid
sequenceDiagram
    participant C as ClientBidiReactor
    participant B as BidiStreamBridge (c2s / s2c)
    participant S as ServerBidiReactor
    participant E as CallbackExecutor (2 threads)

    Note over S: 构造时 attach 并 StartRead(&in) [APP -> RUNTIME_READ]
    C->>B: AddHold() [holds=1] -> StartCall()
    C->>B: StartRead(&in) [APP -> RUNTIME_READ]
    C->>B: StartWrite(&req1) [APP -> RUNTIME_WRITE, ops++]
    B-->>E: flush 完成 -> req1 归还 APP -> C.OnWriteDone(1)
    B-->>E: 投递 req1 给 S -> in 归还 APP -> S.OnReadDone(1)
    S->>B: StartWrite(queue.front()) [APP -> RUNTIME_WRITE]
    S->>B: StartRead(&in) [继续收包]
    C->>B: StartWritesDone() -> C.OnWritesDoneDone(1)
    B-->>E: c2s 关闭 -> S.OnReadDone(0 EOF)
    S->>B: 写队列排空后 Finish(OK) -> s2c 关闭
    B-->>E: server_active_ops==0 -> S.OnDone() -> delete this
    B-->>E: s2c 读空 -> C.OnReadDone(0 EOF)
    Note over C,B: 仅当 server_finished && client_active_ops==0 && holds==0
    C->>B: 外部线程 RemoveHold() [holds=0]
    B-->>E: 突破屏障 -> C.OnDone(OK)
```

关键对象与所有权/屏障不变量：

| 对象 / 字段 | 职责 | 持有方 / 改写时机 | 核心不变量 |
|---|---|---|---|
| `OwnedMessage::owner` | 标记单条消息缓冲区当前归属 | `StartRead`/`StartWrite` 时切入 `RUNTIME_*`；回调前切回 `APP` | 非 `APP` 期间，应用不得写入、移动或析构该缓冲区 |
| `std::deque<OwnedMessage>` | 应用层待发送消息队列 | 仅由对应端 Reactor 在持锁下入队和队首出队 | 必须用 `std::deque`（元素地址稳定）而非 `std::vector`，且仅队首处于 `StartWrite` |
| `client_active_ops_` / `server_active_ops_` | 在途异步操作计数 | `Start*` / 调度 `OnCancel` 时 `+1`；对应 `On*Done` / `OnCancel` **返回后** `-1` | 计数归零前绝不调度 `OnDone`，杜绝 `OnDone` 与其他回调并发 |
| `client_holds_` | 客户端外部线程存活门禁 | 仅允许在 `StartCall()` 前 `AddHold()`；外部线程退出前 `RemoveHold()` | `client_holds_ > 0` 时即使服务端已 `Finish()` 也不得触发 `OnDone` |

## 2. 上游 gRPC 源码走读（`v1.72.0`）

对应实现分布于以下四个核心文件（固定参考 [`v1.72.0`](https://github.com/grpc/grpc/releases/tag/v1.72.0)）：

1. **客户端与服务端回调基类**：
   - [`include/grpcpp/support/client_callback.h`](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/client_callback.h) 定义了 `ClientBidiReactor<Request, Response>`，以及 `AddHold()`、`RemoveHold()`、`StartCall()`、`StartRead()`、`StartWrite()`、`StartWritesDone()` 与 `OnDone(const Status&)` 的契约注释；
   - [`include/grpcpp/support/server_callback.h`](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/server_callback.h) 定义了 `ServerBidiReactor<Request, Response>`，包含构造函数中可发起的 `StartRead()`、`StartWrite()`、`Finish()`、`OnCancel()` 与无参终态 `OnDone()`。
2. **底层批处理与回调派发粘合**：
   - [`include/grpcpp/impl/call_op_set.h`](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/impl/call_op_set.h) 把 C++ Reactor 的单步读写封装进 C-core 批处理操作集（`CallOpSendMessage`、`CallOpRecvMessage` 等），持有指向用户消息指针的借用引用直至批处理完成；
   - [`src/core/lib/surface/call.cc`](https://github.com/grpc/grpc/blob/v1.72.0/src/core/lib/surface/call.cc) 通过 `grpc_call_start_batch()` 把发送、接收、半关闭与状态收口交给下层通道过滤器与 `chttp2` 传输层，并在全部在途批次完成时派发最终完成回调。

### 同步核对上游符号的检索命令

```bash
rg -n "class ClientBidiReactor|AddHold|RemoveHold|StartWritesDone|OnDone" \
  include/grpcpp/support/client_callback.h
rg -n "class ServerBidiReactor|StartRead|StartWrite|Finish|OnCancel|OnDone" \
  include/grpcpp/support/server_callback.h
rg -n "CallOpSendMessage|CallOpRecvMessage|grpc_call_start_batch" \
  include/grpcpp/impl/call_op_set.h src/core/lib/surface/call.cc
```

### 可迁移的 5 项工程手法

1. **单飞约束（1 In-Flight Per Direction）+ 调用侧排空队列**：把“并发多条请求如何排队”留在应用层可控的 `std::deque` 上，运行时每条流只需跟踪单个读槽位和单个写槽位，也顺便让背压和取消极其简单。
2. **在回调返回之后才递减 `active_ops_`** ：不能在触发 `OnReadDone`/`OnWriteDone` 之前就扣减计数；否则在多线程调度下，另一条线程收到 `Finish` 后可能会先一步把 `OnDone` 投递出来并销毁对象。
3. **不在持有状态机互斥锁时执行用户虚函数回调**：运行时锁（`BidiStreamBridge::mu_`）只在推进状态、摘取消息和拷贝回调指针时短暂持有，随后解锁再进 `On*Done`，防止用户回调里立刻调用 `StartRead`/`StartWrite` 或拿用户锁导致死锁。
4. **外置显式 Hold 计数替换隐式猜测**：当非回调线程（定时器、上游 Kafka 消费者等）需要投递消息给 Reactor 时，通过 `AddHold`/`RemoveHold` 显式声明引用区间，比用 `shared_ptr` 到处乱传更能把析构点收敛在唯一的 `OnDone`。
5. **用 `delete this` 收拢自销毁路径**：在服务端把堆分配的 Reactor 的释放点唯一绑定在 `OnDone()` 里，只要状态机保证 `OnDone` 只调用一次且之后不再解引用任何 Reactor 指针，生命周期就是封闭可证的。

### 不适用边界（反例）

- **单线程极简脚本或内部低频调用工具**：如果一次只需顺序发一个请求等结果，阻塞同步 Stub 或 `std::future` 接口比手写 `StartRead`/`OnReadDone` + 队列 + `AddHold` 心智负担小得多。
- **要求由网络库替业务缓存无限多未发送消息的场景**：Callback Reactor 刻意要求“上一次没写完就不能塞下一条”，不适合把大量未背压的数据一股脑丢给库内部无界排队。

## 3. 故障定位表与 PR 评审练习

### 第一断点定位表

| 故障现象 | 第一断点检查点 | 常见根因 | 修复方向 |
|---|---|---|---|
| 偶发崩溃在序列化阶段，或收到对端乱码内容 | 发送队列容器类型与 `StartWrite` 位置 | 用 `std::vector` 存待发消息并在 `StartWrite(&q.back())` 在途时继续 `push_back`，扩容导致悬空指针 | 改用指针稳定的 `std::deque`，且只把 `q.front()` 交给 `StartWrite`，直到 `OnWriteDone` 才 `pop_front` |
| 服务端刚连上还没写完数据，客户端 `OnDone` 已经触发把连接删了 | `AddHold()` 调用位置或外部线程启动顺序 | `AddHold()` 写在了 `StartCall()` 之后，或者根本没调 `AddHold()` | 确保所有外部引用所需的 `AddHold()` 全部在 `StartCall()` 之前完成 |
| 压测结束后服务进程里 Reactor 对象数量只增不减 | `client_holds_` 与 `active_ops_` 快照 | 某条异常分支（如 `OnWriteDone(false)` 或 `OnCancel()`）漏了 `RemoveHold()` 或漏了调用 `Finish()` | 核对每个 `AddHold` 对应唯一 `RemoveHold`，保证 `OnCancel` 或 `OnReadDone(false)` 后最终必进 `Finish` |
| `OnDone` 正在执行 `delete this`，同时另一个线程还在跑 `OnCancel` | `BidiStreamBridge` 的 `active_ops_` 递减时机 | 在调度回调前就把 `active_ops_` 减掉，或者在 `TryCancel` 后没等 `OnCancel` 返回就触发 `OnDone` | 把 `active_ops_--` 严格放在 `target->On*()` 调用返回之后 |

### PR 变更评审练习

假设同事为了简化 `FanoutEchoServerReactor`，提交了如下修改：

```cpp
void FanoutEchoServerReactor::OnReadDone(bool ok) {
    if (ok) {
        OwnedMessage r1{0, in_msg_.payload + "#1"};
        OwnedMessage r2{0, in_msg_.payload + "#2"};
        StartWrite(&r1); // 缺陷 1：栈局部变量地址传给异步 StartWrite
        StartWrite(&r2); // 缺陷 2：连续两次 StartWrite 违反单飞契约
        StartRead(&in_msg_);
    } else {
        Finish(Status{StatusCode::kOk, ""});
        delete this;     // 缺陷 3：未等待 OnDone 屏障就自毁
    }
}
```

请指出这处片段里的三处致命问题：
1. **栈变量悬空指针（UAF）**：`r1` 与 `r2` 在 `OnReadDone` 返回那一刻就已销毁，异步底层写线程读取时直接踩栈内存；
2. **违规双写（`DOUBLE_START_WRITE`）**：未等第一条 `OnWriteDone` 返回就发起第二次 `StartWrite`，应该存入成员 `std::deque<OwnedMessage>` 并在 `OnWriteDone` 中驱动下一条；
3. **绕过 `OnDone` 提前销毁**：调用 `Finish()` 后可能仍有先前在途的 `StartWrite` 或 `OnCancel` 尚未返回，直接在 `OnReadDone` 里 `delete this` 会导致后续回调踩野指针。

## 4. C++20 实验与实时验证

实验源码位于 [code/](code/)，无任何第三方库依赖（仅用标准 C++20 线程与同步原语）：

- [CMakeLists.txt](code/CMakeLists.txt)：Linux 平台校验、`-Wall -Wextra` 与 3 组 `ctest` 验证用例；
- [callback_executor.hpp](code/callback_executor.hpp) / [callback_executor.cpp](code/callback_executor.cpp)：2 线程回调线程池（含定时延时写完成以制造真实全双工并发重叠）；
- [ownership_tracker.hpp](code/ownership_tracker.hpp) / [ownership_tracker.cpp](code/ownership_tracker.cpp)：消息借用所有权状态（`APP` / `RUNTIME_READ` / `RUNTIME_WRITE`）、并发水位统计、违规拦截记录及 `OnDone` 后置调用检测；
- [bidi_runtime.hpp](code/bidi_runtime.hpp) / [bidi_runtime.cpp](code/bidi_runtime.cpp)：贴合上游签名的 `ClientBidiReactor`、`ServerBidiReactor` 与线程安全的 `BidiStreamBridge` 状态机；
- [test_reactors.hpp](code/test_reactors.hpp) / [test_reactors.cpp](code/test_reactors.cpp)：1-to-2 扇出服务端、全双工队列客户端、`AddHold` 客户端以及刻意触发违规的测试 Reactor；
- [bidi_scenarios.hpp](code/bidi_scenarios.hpp) / [bidi_scenarios.cpp](code/bidi_scenarios.cpp) / [main.cpp](code/main.cpp)：三组端到端场景编排与 CLI 入口。

### 在 Linux 或 WSL2 构建并运行测试

所有构建和产物均放在系统 `/tmp` 临时目录中，退出后自动清理，不污染仓库目录：

```bash
(
  set -euo pipefail
  build=$(mktemp -d /tmp/day023-build-XXXXXX)
  trap 'rm -rf -- "$build"' EXIT
  cmake -S step2/week-04-grpc/day-023-bidi-reactor/code -B "$build"
  cmake --build "$build" --parallel 4
  (cd "$build" && ctest --output-on-failure -V)
)
```

### 实测输出（WSL2 Linux 6.6.87 / GCC 13.3.0 / CMake 3.28.3）

在 WSL2 Ubuntu 24.04（`g++ 13.3.0`、`cmake 3.28.3`、`-Wall -Wextra`）下零警告编过，并运行全部 3 项 CTest、5 次连续压测以及 `-fsanitize=address,undefined` 检错全通过，实测输出如下：

```text
1: === Scenario 1: bidi_ownership_trace ===
1: [trace] total_events=47 max_concurrent_reads=1 max_concurrent_writes=1 violations=0 post_done_events=0
1:   #1 [server] StartRead msg=0 own=APP -> RUNTIME_READ ops=1
1:   #3 [client] StartRead msg=0 own=APP -> RUNTIME_READ ops=1
1:   #4 [client] StartWrite msg=1 own=APP -> RUNTIME_WRITE ops=2 (req-1)
1:   #5 [client] OnWriteDone msg=1 own=RUNTIME_WRITE -> APP ops=2 (ok=1)
...
1:   #19 [client] StartWritesDone msg=0 own=- ops=3
...
1:   #25 [server] OnReadDone msg=0 own=RUNTIME_READ -> APP ops=2 (ok=0(EOF))
...
1:   #41 [server] Finish msg=0 own=- ops=1 (OK)
1:   #42 [client] OnReadDone msg=6 own=RUNTIME_READ -> APP ops=1 (ok=1:req-3#2)
1:   #43 [client] StartRead msg=0 own=APP -> RUNTIME_READ ops=2
1:   #44 [server] OnDone msg=0 own=- ops=0 (self-cleanup)
1:   #45 [server] ReactorDestroyed msg=0 own=- ops=0 (~FanoutEchoServerReactor)
1:   #46 [client] OnReadDone msg=0 own=RUNTIME_READ -> APP ops=1 (ok=0(EOF))
1:   #47 [client] OnDone msg=0 own=- ops=0 (OK)
1: PASS: Scenario 1 verified full-duplex ownership handoffs and OnDone barrier.
1/3 Test #1: day023_bidi_ownership_trace ................   Passed    0.03 sec

2: === Scenario 2: client_hold_and_async_producer ===
2: [at 35ms] server_finished=1 holds=1 client_on_done=0
2: [after RemoveHold] client_on_done=1 status=PERMISSION_DENIED
2: [hold leak probe] waitForDone(40ms)=timeout server_finished=1 holds=1
2: PASS: Scenario 2 verified AddHold protection and missing-RemoveHold diagnosis.
2/3 Test #2: day023_client_hold_and_async_producer ......   Passed    0.10 sec

3: === Scenario 3: violation_guard_and_safe_teardown ===
3: [faulty client] double_write=1 write_after_half_close=1 server_destroyed=1
3: [mid-stream TryCancel] mutated_while_lent=1 status=CANCELLED post_done_events=0 server_destroyed=1
3: PASS: Scenario 3 verified violation guards, TryCancel propagation, and safe teardown.
3/3 Test #3: day023_violation_guard_and_safe_teardown ...   Passed    0.04 sec

100% tests passed, 0 tests failed out of 3
```

对照运行结果与运行前预测：
- **Scenario 1**：47 条事件里客户端与服务端读写完全交错推进，但 `max_concurrent_reads=1`、`max_concurrent_writes=1`、`violations=0`、`post_done_events=0`；服务端 `#44` 执行 `OnDone` 触发 `#45` 析构自毁，客户端收到全部 6 条扇出回复并在读到 `#46` EOF 后触发 `#47 OnDone(OK)`。
- **Scenario 2**：第 35ms 时服务端已 `server_finished=1`，但 `holds=1` 成功阻拦了 `client_on_done=0`；外部线程在 60ms 释放 `RemoveHold` 后 `OnDone` 带着原封不动的 `PERMISSION_DENIED` 顺利触发；泄漏探针也如实观察到了 `waitForDone(40ms)` 超时停在 `holds=1`。
- **Scenario 3**：运行时准确拦截了双写（`double_write=1`）、半关闭后再写（`write_after_half_close=1`）以及写借用期间原地修改缓冲（`mutated_while_lent=1`），并在 `TryCancel` 后有序收口。

*(注：本实验已完整验证于 WSL2 Linux x86_64 环境，其中多线程交错事件编号随调度略有浮动；未使用上游完整 `grpc++` 库进行真实网络构建。)*

## 5. 迁移检查表

- **接口与生命周期**：每个异步操作是否在设计文档中写明“交出所有权点”和“交还所有权点”，并由状态断言保护单飞？
- **测试覆盖**：是否在 AddressSanitizer 下覆盖“并发全双工读写”“服务端早退 + `AddHold` 延迟释放”与“在途写中途取消”三类场景？
- **可观测性**：能否通过指标或日志直接看到当前的 `active_ops` 与 `holds` 计数，以定位 `OnDone` 迟迟不触发的对象泄漏？

## 6. 练习与自测

- **基础题**：在 `FanoutEchoServerReactor` 里把 1-to-2 改成 1-to-5 扇出，并开启更大的 `write_delay`（如 `15ms`），观察客户端读端在客户端尚未 `StartWritesDone` 时就能陆续收到早期响应。
- **进阶题**：给 `ClientBidiReactor` 增加一条外部线程周期推送消息的逻辑（使用 `AddHold()` 保护），在收到服务端 `PERMISSION_DENIED` 后测试外部线程如何通过原子关闭标记安全退出并最终 `RemoveHold()`。
- **挑战题**：参考 Day 23 的 `OwnershipTracker`，为项目里已有的异步网络回调接口实现一个 Debug 期编译开关守卫，当缓冲区处于借用期时一旦发生二次读写或提前析构就立即打印调用点。

<details>
<summary>自测题与答案（点击展开）</summary>

1. **为什么 `ClientBidiReactor::AddHold()` 必须在 `StartCall()` 之前调用？**
   > `StartCall()` 一旦发出，RPC 可能在微秒级就从本地过滤器或快速失败后端直接结束并满足 `server_finished && active_ops == 0`。若先调 `StartCall()` 再去调用 `AddHold()`，可能此时 `OnDone` 已经在另一个回调线程里开始执行并销毁了 Reactor，`AddHold()` 就会变成一次竞态或 UAF。
2. **为什么同一个 Reactor 不能用 `std::vector<Response>` 存待发送消息并一边 `push_back` 一边 `StartWrite(&q.back())`？**
   > 一方面，连续两次 `StartWrite` 本身违反单飞约束；另一方面，即使只让队首处于 `StartWrite`，向 `std::vector` 尾部 `push_back` 新消息仍可能触发底层重新分配和搬移，让运行时持有的队首元素指针当场失效。使用 `std::deque`（或对象节点链表）才能保证插入新元素不移动既有元素地址。
3. **为什么 `OnDone()` 是执行 `delete this` 的唯一安全时机，而在 `Finish()` 之后立刻 `delete this` 是错的？**
   > `Finish()` 只是服务端向运行时提交终结状态的操作，调用它时可能仍有更早发起的 `OnWriteDone` 或 `OnCancel` 尚未执行完毕。只有在运行时确认 `server_finished`、所有挂起操作计数 `active_ops == 0` 之后才触发 `OnDone()`，并且确保之后再也不访问该 Reactor 指针。

</details>

## 7. 模式卡片与下节预告

- **模式名称**：Explicit Ownership Borrow + Hold-Gated Terminal Barrier（显式缓冲借用与引用计数终态屏障）
- **核心不变量**：单方向同时最多 1 个在途读写操作；缓冲区借用期内只读/独占；仅当终结条件与所有操作计数及 Hold 计数全部归零时，才触发唯一的 `OnDone`。
- **下节预告 · Day 24**：[半关闭与最终状态](../../ROADMAP.md#w4--grpc)——沿着今天已经见到的 `StartWritesDone()` 与 `Finish()` 往下追，拆解客户端关闭上行写端后服务端如何继续完整下发响应流，并最终通过 HTTP/2 `TRAILING HEADERS` 收敛 `grpc-status`。
