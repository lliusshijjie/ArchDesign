# gRPC 第四课 · Deadline 与取消传播

[第三课 · 半关闭与最终状态](../day-024-half-close-and-status/README.md) · [Day 25 实验](code/) · [本周导读](../00-primer.md)

上节课最后留了一个问题。Agent 通过一条双向流发了 100 个请求，已经收到 80 条响应。假如只剩 `request_id=42` 等得太久，你会调用 `ClientContext::TryCancel()` 吗？

**如果还想保留另外 19 个请求，就不能用它来取消第 42 号请求。** `ClientContext` 绑定一次 RPC。同一条双向流里的 100 条消息共用一个 RPC，gRPC 不知道业务字段 `request_id` 的含义。

```text
TCP connection
  |
  +-- Stream 1   AgentService.Session      一个 ClientContext
  |     +-- request_id=42                 一条业务消息
  |     +-- request_id=43
  |     +-- ...
  |
  +-- Stream 3   PolicyService.GetPolicy   另一个 ClientContext
```

今天先把第 42 号请求单独做成一次查询 RPC，观察它如何超时、如何通知下游停止工作。最后再把它放回长流，解决那 20 个回调的去留。

## 一、网关已经花了 30 ms，下游还能用多久？

Agent A 向网关 B 查询软件安装策略。B 做身份校验，再去后端 C 查数据库。A 最多愿意等 120 ms，B 允许一次数据库服务调用最多用 500 ms，C 的慢查询需要 600 ms。

```text
             Agent A             Gateway B              Backend C
   0 ms         |--- GetPolicy ----->|                      |
                |                    |  校验 30 ms          |
  30 ms         |                    |--- Lookup ---------->|
                |                    |    剩约 90 ms        |  查询需 600 ms
                |                    |                      |
 120 ms         X                    X                      X
             等待到期              结束等待              请求停止查询
```

图里暂时忽略传输和调度开销。A → B 和 B → C 是**两次 RPC**。B 在第一段里是服务端，在第二段里是客户端。B 创建第二次调用时，决定了 C 能用多长时间。

| 概念 | 这次查询中的含义 |
|---|---|
| Timeout | 最多愿意等多久。A 选择了 120 ms |
| Deadline | 最晚等到哪个时刻。A 在 `t₀` 开始，截止点为 `t₀ + 120 ms` |
| Remaining budget | 从现在到截止点还有多久。B 校验结束时约剩 90 ms |

```text
下游可用时间 = min(上游截止点 - 当前时刻, 本地上限)
             = min(120 ms - 30 ms, 500 ms)
             = 90 ms
```

如果 B 每次都给 C 一个全新的 120 ms，C 就可能工作到第 150 ms。A 在第 120 ms 已经放弃，后面 30 ms 仍在占用连接和线程。反过来，如果 B 的本地上限只有 50 ms，C 最晚应在第 80 ms 左右结束，B 还可以用剩余时间处理失败并回复 A。

实际服务还可以为返回路径预留时间。例如留 10 ms 给 B 整理结果、编码和回包，C 就只分到约 80 ms。这个余量由业务决定，课程实验没有扣除它。

## 二、在真实的 gRPC C++ 中设置与传递截止时间

### 2.1 客户端 A 在发起调用前设置截止点

gRPC 默认没有有限的截止时间。对于有明确等待上限的查询，可以在把 `ClientContext` 交给 Stub 之前设置它。下面的 C++ 片段对应 [gRPC v1.72.0 的 ClientContext](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/client_context.h#L247-L257)。

```cpp
#include <chrono>
#include <grpcpp/client_context.h>

void SetQueryDeadline(grpc::ClientContext& ctx) {
    using namespace std::chrono;
    ctx.set_deadline(system_clock::now() + milliseconds{120});
}
```

每次 RPC 用一个新的 `ClientContext`。异步调用时，让它和本次调用的状态一起存活到完成回调。连接建立、等待可用连接、排队和执行都会消耗这段时间。一次 `StartRead()` 或 `StartWrite()` 完成，截止点也不会重新计算。

### 2.2 为什么在线路上发送的是 `grpc-timeout`？

两台机器的时钟可能有偏差。gRPC 在发送请求头时计算剩余时长，在接收端按照当地时钟重建截止点。假设发出时恰好还剩 90 ms，请求头可以这样表示。

```text
HEADERS
    :method       POST
    :path         /PolicyService/Lookup
    grpc-timeout  90m
```

`grpc-timeout` 最多包含 8 位数字和一个单位。`H`、`M`、`S` 分别代表小时、分钟、秒，`m`、`u`、`n` 分别代表毫秒、微秒、纳秒。尤其要区分 `90m` 和 `90M`。

回到第一课的分层，`grpc-timeout` 随 RPC 的初始 HEADERS 发送，业务字段 `request_id` 在 DATA 里的 Protobuf 消息中。后续每一条 DATA 都沿用这次 RPC 的截止点。

可以直接看 [GrpcTimeoutMetadata 的编解码](https://github.com/grpc/grpc/blob/v1.72.0/src/core/call/metadata_batch.cc#L166-L185)。发送端做减法，接收端做加法。这个设计避免了直接比较两台机器的墙上时钟，但传输耗时、编码取整和线程调度仍会影响实际观察时间。参见 [gRPC 协议](https://github.com/grpc/grpc/blob/v1.72.0/doc/PROTOCOL-HTTP2.md#requests) 和 [Deadlines 指南](https://grpc.io/docs/guides/deadlines/)。

### 2.3 网关 B 如何把两次 RPC 关联起来？

在 B 的 Callback 服务中，入站调用带有 `CallbackServerContext`。直接创建一个空的 `ClientContext`，gRPC 无从知道这次出站查询属于哪个上游请求。可以显式建立父子关系，并限制本地等待上限。

```cpp
#include <algorithm>
#include <chrono>
#include <memory>
#include <grpcpp/client_context.h>
#include <grpcpp/server_context.h>

std::unique_ptr<grpc::ClientContext> MakeLookupContext(
    const grpc::CallbackServerContext& incoming,
    std::chrono::milliseconds local_cap) {
    const auto now = std::chrono::system_clock::now();
    const auto end = std::min(incoming.deadline(), now + local_cap);
    if (end <= now) {
        return nullptr;  // 已经没有时间，调用方可以直接处理超时
    }

    grpc::PropagationOptions options;
    options.enable_deadline_propagation()
           .enable_cancellation_propagation();
    auto child = grpc::ClientContext::FromCallbackServerContext(incoming, options);
    child->set_deadline(end);
    return child;
}
```

B 在校验完成后调用 `MakeLookupContext(*incoming, std::chrono::milliseconds{500})`。如果返回空指针，就不发起下游调用。否则，B 把这个上下文保存在本次下游调用对象里，直到下游完成。代码显式打开两项传播，便于看清它们各自解决的问题。

- **截止时间传播**限制最晚等待时刻。即使 B 希望再等 500 ms，父调用的截止点依然有效。
- **取消传播**解决提前离开的问题。假如 A 在第 40 ms 主动取消，B 和 C 还有大约 80 ms 预算，此时只传截止时间会让下游继续等。

源码入口是 [FromCallbackServerContext](https://github.com/grpc/grpc/blob/v1.72.0/src/cpp/client/client_context.cc#L90-L106)。它记录父调用与传播选项。创建底层 Call 时，[Call::InitParent](https://github.com/grpc/grpc/blob/v1.72.0/src/core/lib/surface/call.cc#L138-L168) 合并截止点并记录是否继承取消。若是同步服务，入口为 `FromServerContext`。

## 三、时间到了，哪段代码让工作停下来？

上一课里，客户端调用 `StartWritesDone()` 后仍然希望收到计算结果。现在用户关闭了查询页面，Agent 可以主动放弃这次调用。把这两种操作和超时放到一起比较。

| 客户端动作或事件 | 作用范围 | 客户端随后观察什么 |
|---|---|---|
| `StartWritesDone()` | 停止当前 RPC 的上行写入 | 继续读响应，等待最终状态 |
| `ctx.TryCancel()` | 尝试取消整个 RPC | 若取消生效，通常在 `OnDone` 收到 `CANCELLED` |
| 到达 deadline | 当前 RPC 的等待预算耗尽 | 本地超时先发生时，`OnDone` 收到 `DEADLINE_EXCEEDED` |

`TryCancel()` 尽力而为。假如成功响应先到达，调用仍有可能成功。它返回时，已发起的读写仍可能有回调在路上。要以 [ClientContext 的取消契约](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/client_context.h#L347-L360) 和最终 `OnDone(status)` 为准。

### 3.1 追一遍真实源码

```text
 A 的截止定时器触发                  A 主动调用 TryCancel()
 Call::Run()                         grpc_call_cancel()
          |                                  |
          +------------ CancelWithError <----+
                              |
                 已经发出请求头的活动流
                              |
            A -- RST_STREAM(CANCEL) --> B
                                         |
                             入站 Call 感知取消
                                /             \
                      B 的 OnCancel()       关联的子 Call
                             |                  |
                      通知业务任务停止      B 通知 C 取消
```

从左边看，[Call::UpdateDeadline](https://github.com/grpc/grpc/blob/v1.72.0/src/core/lib/surface/call.cc#L314-L358) 检查截止点。已经过期就直接发起取消，否则通过 EventEngine 安排定时任务。到期后 `Call::Run()` 进入取消路径。

从右边看，[ClientContext::TryCancel](https://github.com/grpc/grpc/blob/v1.72.0/src/cpp/client/client_context.cc#L139-L147) 在已有底层调用时经 `grpc_call_cancel` 请求取消。若调用还没绑定，它会先记录取消请求。

图中画的是连接可用时的一条典型路径。[HTTP/2 传输层](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/chttp2_transport.cc#L2159-L2176) 会检查流状态，客户端尚未发出请求头时无需发复位帧。跨网关时，B 通过[父子调用关系](https://github.com/grpc/grpc/blob/v1.72.0/src/core/lib/surface/call.cc#L215-L231)通知自己的下游，A 的帧只到 B 为止。

### 3.2 用真实 HTTP/2 帧验证

用 `grpcio 1.72.0` 在本机建立一条明文回环连接，通过 TCP 转发程序记录帧并用 HPACK 解码请求头。客户端在同一个 Channel 上依次启动三次 `/AgentService/Session`。每次服务端都先回一条 `pong`，然后继续等下一条消息。

| Stream ID | 收到第一条回复后 | 记录到的请求头 `grpc-timeout` | 客户端发出的结束信号 | 客户端最终状态 |
|---|---|---|---|---|
| 1 | 保持流打开，等 120 ms 总预算耗尽 | `122m` | `RST_STREAM`，错误码 8 | `DEADLINE_EXCEEDED` |
| 3 | 等约 40 ms 主动取消 | `2S` | `RST_STREAM`，错误码 8 | `CANCELLED` |
| 5 | 正常半关闭，读到结束 | `2S` | `DATA + END_STREAM` | `OK` |

这是一次回环实验的记录，第四节的 C++ 实验使用进程内模拟。表里的 `122m` 是当次实际编码值。gRPC Core 对时间有内部精度和取整处理，测试时不宜断言请求头恰好等于 `120m`，详见 [timeout_encoding.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/lib/transport/timeout_encoding.cc#L159-L174)。

**同一个 HTTP/2 错误码 8，只能说明客户端取消了这个流。** 判断触发原因要结合客户端最终状态和本地操作日志。第三次调用还能成功，说明取消一条流可以保留底层连接。HTTP/2 的 [CANCEL(8)](https://github.com/grpc/grpc/blob/v1.72.0/doc/PROTOCOL-HTTP2.md#errors) 和 gRPC 的 [状态码](https://grpc.io/docs/guides/status-codes/) 属于不同协议层。

### 3.3 服务端的数据库查询会自动停止吗？

假设服务端已经把工作提交给线程池。即使 gRPC 收到取消，线程池里的计算、已经发出的数据库查询也可能继续。服务端需要让它们能感知取消。

```text
ServerReactor::OnCancel()
    |
    +-- 标记 stopping，拒绝新任务
    +-- 通知已有任务停止，唤醒可中断的等待
    +-- 检查能否 Finish
              |
              +-- 正在写，等 OnWriteDone 归还消息
              +-- 任务仍会访问 Reactor，等任务退出或解除引用
              +-- 条件满足且尚未 Finish，调用一次 Finish
                                      |
                       其他回调都已返回，进入 OnDone()
```

对照第二课的 [OnCancel 与 maybeFinishLocked](../day-023-bidi-reactor/code/test_reactors.cpp#L76-L106)。如果取消发生在一次 `StartWrite(&queue.front())` 期间，队首还被写操作引用。直接 `queue.clear()` 或 `delete this` 都可能让正在使用的地址失效。可以丢弃尚未提交的消息，正在写的那一条要保留到 `OnWriteDone`。

`OnCancel` 可能和读写回调并发。用同一套同步机制保护取消标志、在途写和 `finish_called`。服务端即便收到 `OnCancel`，仍要确保调用过一次 `Finish`。回调里只发出停止信号，避免阻塞等待线程退出。耗时任务可分段检查停止标志，阻塞查询要利用数据库驱动提供的取消或超时接口。

在服务端 Callback API 中，也可以在上下文仍有效时用 [IsCancelled()](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/server_context.h#L176-L187) 检查取消。它只返回布尔值，不能区分用户离开、上游超时和连接中断。A 看到 `DEADLINE_EXCEEDED` 时，C 可能先看到上游取消，也可能先触发自己的定时器。两端无需得到相同的错误码。

客户端看到超时、服务端观察到取消、数据库实际停下，是三个可以分别记录的时刻。参见 [C++ Callback FAQ 第 17–19 问](https://grpc.io/docs/languages/cpp/best_practices/#callback-streaming-api) 和 [Cancellation 指南](https://grpc.io/docs/guides/cancellation/)。

## 四、运行 Day 25 的三个 C++ 实验

在 Linux 或 WSL2 下，从仓库根目录执行。这个实验只需要 CMake 和支持 C++20 的编译器，使用 `steady_clock`、线程和条件变量模拟调用链，无需安装 gRPC。

```bash
cd step2/week-04-grpc/day-025-deadline-cancellation
cmake -S code -B build
cmake --build build --parallel
ctest --test-dir build --output-on-failure
./build/day025_deadline_cancellation all
```

也可以把 `all` 换成下面三个场景名。先看 [main.cpp](code/main.cpp#L6-L24) 如何选择实验，再从 [deadline_scenarios.cpp](code/deadline_scenarios.cpp) 的断言追进 [CallContext](code/deadline_context.hpp#L30-L76)。

### 实验一 · `timeout-header`

[场景入口](code/deadline_scenarios.cpp#L31-L80) 故意创建一个已经过期 5 ms 的调用。如果在发包前先检查，还有必要占用下游资源吗？

```text
[grpc-timeout] input=150000000ns -> wire=150000u
[short-circuit] status=DEADLINE_EXCEEDED wire_requests_sent=0
```

这里的 `wire_requests_sent` 是模拟计数器。[教学编码器](code/deadline_context.cpp#L18-L49) 优先使用能放进 8 位数字的最细单位，因此 150 ms 编成 `150000u`。过期值在该实验中记作 `0n`，场景直接结束，没有把它发到网络上。

### 实验二 · `deadline-propagation`

[场景入口](code/deadline_scenarios.cpp#L82-L139) 对应开头的 120 ms 查询。一次运行得到如下结果。

```text
[budget] wire_A->B=120000u wire_B->C=89842783n (89ms) elapsed=120ms C_status=DEADLINE_EXCEEDED cleanups=3
```

先读 [deriveChild](code/deadline_context.cpp#L99-L128)。它在派发时重新计算剩余时间，取父调用余额和本地上限的较小值，然后模拟一次编解码。所有上下文共享本机单调时钟，所以实验还可以直接用父截止点限制子截止点。

再读 [waitWorkOrInterrupt](code/deadline_context.cpp#L173-L196)。假设 C 从第 30 ms 开始工作，需要 600 ms，等待的目标时刻如何选择？

```cpp
const TimePoint work_done_at = Clock::now() + work_duration;
const TimePoint wake_at = std::min(work_done_at, deadline_);
```

正常完成要等到第 630 ms，截止点在第 120 ms。条件变量等到较早的时刻，也能被显式取消提前唤醒。用 `sleep_for(600ms)` 再检查超时，就已经浪费了约 510 ms。

本例中 C 首先从等待中发现到期，随后 B 主动调用 `checkStatus()`。观察 [断言](code/deadline_scenarios.cpp#L119-L131) 要看预算缩短、总耗时与清理顺序，毫秒数会随调度变化。实验没有一个后台定时器同时唤醒 A、B、C。

### 实验三 · `cancel-propagation`

[场景入口](code/deadline_scenarios.cpp#L141-L189) 把总预算放宽到 2 秒。C 的工作线程原计划等待 1.5 秒，A 在约 40 ms 时主动取消。

```text
[explicit cancel] elapsed=40ms C_status=CANCELLED cleanups=3
```

[子调用列表](code/deadline_context.hpp#L69-L75) 保存 `weak_ptr`。跟进 [propagateCancel](code/deadline_context.cpp#L135-L156)，重点看锁的范围。

```text
A.cancel()
  |
  +-- 持锁记录第一个终止原因，把存活的子节点提升为 shared_ptr
  +-- 解锁，notify_all() 唤醒等待者，再逐级通知 B、C
  +-- C 关闭游标 -> C 释放锁 -> B 清理网关资源
```

临时的 `shared_ptr` 让遍历期间节点保持存活。递归和清理都在父锁外执行，避免清理函数重入时再次争夺同一把锁。[runCleanupsOnce](code/deadline_context.cpp#L214-L229) 在锁内设置标志并取出回调，在锁外逆序执行。场景最后再次请求清理，计数仍为 3。

注意，这些钩子记录的是模拟清理动作，真实服务应确保工作线程已停止使用资源，再把连接归还连接池。这里的逆序由实验代码实现，跨进程的 gRPC 服务没有全局清理顺序保证。

## 五、回到那 20 个还没收到响应的请求

把查询重新放回 `AgentService.Session`。这次 A 希望一直保持长流，只有第 42 号查询需要在 120 ms 内得到答复。把 120 ms 设置给整个 `Session` 会让所有请求共享这条截止线，连第 119 ms 刚发出的心跳也只剩约 1 ms。

### 5.1 只有一条消息超时

发送前，先为每个业务请求登记回调和单独的计时器，以免响应先到。收到响应、定时器触发、流意外结束，这三条路径都可能尝试完成同一个请求。

```text
OnReadDone(true)   收到 42 的响应 ----+
                                      |
业务定时器          42 等待超时 ------+---> 取走 pending[42] ---> 锁外回调
                                      |
OnDone(status)     整条流结束 --------+
```

关键在于让三条路径竞争**同一个回调的所有权**。下面用 C++17 的 `extract` 示范单条请求如何完成。假设一个会话内的 ID 不复用，登记时持同一把锁，保证回调有效。

```cpp
#include <cstdint>
#include <functional>
#include <mutex>
#include <unordered_map>

enum class Result { Reply, Timeout, StreamClosed };
using Callback = std::function<void(Result)>;

struct Pending {
    std::mutex mu;
    std::unordered_map<std::uint64_t, Callback> callbacks;

    void complete(std::uint64_t id, Result result) {
        decltype(callbacks)::node_type node;
        {
            std::lock_guard lock(mu);
            node = callbacks.extract(id);
        }
        if (node) {
            node.mapped()(result);
        }
    }
};
```

若定时器先取走 `42`，迟到的响应就找不到回调。若响应先到，计时器随后触发也不会重复通知。回调在锁外执行，可以安全地再次进入这张表。这里省略了响应正文、定时器撤销和业务线程调度。

本地计时器只能结束本地等待。如果还希望后端停止计算，需要在业务协议中定义按 ID 取消的消息，或把需要独立取消的操作拆成单独 RPC。

### 5.2 整条流以 `UNAVAILABLE` 结束

回到[第三课的思考题](../day-024-half-close-and-status/README.md)。假设每个请求只需要一次响应，已经完成的 80 个请求无需再次通知。对于剩下的 20 个，可以这样处理。

1. 在客户端 `OnDone(status)` 中持锁标记旧会话关闭，阻止新请求登记，再把剩余的回调表整体交换到局部变量。
2. 解锁后撤销相关定时器，向仍在表中的调用者各通知一次流结束，并保留原始 `UNAVAILABLE` 状态。若定时器已经取走了某项，它就不会出现在这张局部表里。
3. 重连后创建新的会话状态。让定时器绑定原会话，或用 `(session_id, request_id)` 做键，避免旧定时器误删新请求。

**能直接重发这 20 条请求吗？** 假设服务端已创建安装任务，响应在回程中丢了。客户端只知道没有收到确认，无法据此判断任务有没有创建。只读查询可以结合剩余预算考虑重试，创建任务要先查询原任务状态，或使用服务端支持的稳定幂等键去重。单纯在客户端维护 `request_id → callback` 无法保证服务端只执行一次。详见 [gRPC 状态码说明](https://grpc.io/docs/guides/status-codes/)。

## 六、课后排查练习

日志显示 A 在第 120 ms 返回了 `DEADLINE_EXCEEDED`，C 却在第 630 ms 才归还数据库连接。应该先看哪里？

- **看 B 发出的 `grpc-timeout`。** 如果 B 处理了 30 ms 后还给 C 500 ms，检查 B 是否创建了独立的 `ClientContext`，以及是否传递了父调用的截止点。
- **看 C 何时感知取消。** 若 C 很早就收到了 `OnCancel`，检查业务线程是否响应停止信号，数据库操作是否支持中断。
- **看最后一个资源使用者何时退出。** 如果查询早已停止，检查是否仍有任务持有游标或连接，清理是否在正确的完成路径上执行。

这三个时间点分别对应预算传播、取消通知和业务清理。把它们记录在同一条请求的日志里，就能定位多出的 510 ms 花在哪里。

下一课进入 [Day 26 · HTTP/2 流量控制](../day-026-stream-flow-control/code/)。如果服务端一直在发送，客户端却迟迟不读，哪一端会先停下来？
