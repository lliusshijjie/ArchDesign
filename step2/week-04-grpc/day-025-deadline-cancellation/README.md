# gRPC 第四课 · Deadline 与取消传播

对应实验 [Day 25 · Deadline and Cancellation](code/)

上一节课，客户端调用 `StartWritesDone()` 之后，仍然会继续读取服务端的响应。

如果服务端一直没有返回结果，客户端要等多久？

默认情况下，gRPC 没有为调用设置有限的截止时间。我们可以在发起 RPC 前，给这次调用设置一个 [Deadline](https://grpc.io/docs/guides/deadlines/)。

但还有一个更值得思考的问题。

**客户端已经超时了，服务端正在执行的代码会停下来吗？**

------

## 一、从一次实际的 RPC 调用开始

假设用户打开软件商店，Agent 需要查询当前终端是否允许安装某个软件。

```text
Agent A                网关 B                策略服务 C
   |                      |                      |
   |---- GetPolicy() ---->|                      |
   |                      |  校验身份，耗时 30 ms |
   |                      |                      |
   |                      |----- Lookup() ------>|
   |                      |                      |  查询策略
   |                      |                      |  耗时 600 ms
```

客户端最多愿意等待 120 ms。

下面是一次真实的 gRPC C++ 实验中，客户端和后端分别打印的日志。

```text
120 ms    A    GetPolicy returned 4
633 ms    C    work complete, cancelled=1
```

状态码 4 表示 `DEADLINE_EXCEEDED`。

第 120 ms，客户端已经结束了这次调用。第 633 ms，后端才完成工作。

注意第二行的 `cancelled=1`。后端在退出前检查了一次，发现调用已经被取消。

那么这 500 多毫秒的工作，能不能省下来？

我们从客户端的代码开始看。

------

## 二、什么是 Deadline？

```cpp
using namespace std::chrono_literals;

grpc::ClientContext ctx;
Query request;
Reply response;

request.set_request_id(42);
ctx.set_deadline(std::chrono::system_clock::now() + 120ms);

auto status = stub->GetPolicy(&ctx, request, &response);
```

注意这一行。

```cpp
ctx.set_deadline(std::chrono::system_clock::now() + 120ms);
```

为什么要加上当前时间？

假设现在是上午 10 点整。

```text
10:00:00.000                              10:00:00.120
     |-----------------------------------------|
     |             Timeout = 120 ms            |
                                               |
                                            Deadline
```

- **Timeout** 表示最多等待多久，对应 C++ 的 `duration`。
- **Deadline** 表示最晚等到哪个时刻，对应 C++ 的 `time_point`。

只看客户端，两种方式似乎没多大区别。

当网关 B 还需要调用另一个服务时，区别就体现出来了。

### 网关应该给后端设置多长的超时时间？

B 收到请求时，服务端上下文 `in` 记录了上游的截止时刻。假设我们忽略这个信息，在校验完身份后重新给后端设置 120 ms。

```cpp
VerifyAgent();  // 已经消耗了 30 ms

grpc::ClientContext child;
child.set_deadline(std::chrono::system_clock::now() + 120ms);

return backend->Lookup(&child, *request, response);
```

把两次调用放到同一条时间轴上。

```text
             0         30                           120       150 ms
             |---------|-----------------------------|---------|
A 等待 B     [=======================================]
B 校验       [=========]
B 等待 C               [=======================================]
                                                     |---------|
                                                     A 已经超时
```

两段代码都写了 `now() + 120ms`，但是两次调用 `now()` 的时刻不同。

A 希望整个查询在第 120 ms 结束，B 却打算等到第 150 ms。

**如果 B 沿用 A 的截止时刻，校验花掉的 30 ms 就会自然扣除。**

```text
A 的截止时刻       第 120 ms
B 当前时刻         第  30 ms
C 剩余可用时间         90 ms
```

如果网关规定，调用策略服务最多只能等 50 ms 呢？

此时取两者中较小的一个。

```cpp
auto deadline = std::min(in->deadline(),
                         std::chrono::system_clock::now() + 50ms);
```

这样 B 最晚等到第 80 ms，还剩约 40 ms 可以处理失败并回复 A。这里暂时忽略网络和调度开销。

------

## 三、Deadline 是如何通过网络传递的？

还记得第一课的 Protobuf 消息吗？

```proto
message Query {
    uint64 request_id = 1;
}
```

这里没有定义任何时间字段，服务端是怎么知道请求还有多久过期的？

gRPC 在 HTTP/2 的请求头中增加了一个字段。

```text
HEADERS
    :path           /Backend/Lookup
    grpc-timeout    90m

DATA
    [5 字节消息头][Query]
```

`90m` 表示 90 毫秒，注意小写的 `m`。

这里有个有意思的细节。

**C++ 接口设置的是绝对截止时刻，网络上传输的却是剩余时长。**

假设 A 和 B 的系统时间相差 2 秒。如果直接把 A 的截止时刻发送给 B，B 可能认为这次请求在到达之前就已经过期了。

打开真实源码 [metadata_batch.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/call/metadata_batch.cc#L166-L185)，重点看发送端和接收端的两次运算。

```text
发送端    剩余时长 = 本地截止时刻 - 当前时间
                        |
                        |  grpc-timeout
                        v
接收端    本地截止时刻 = 当前时间 + 剩余时长
```

双方都使用自己的时钟。沿着刚才的调用链，A 发给 B 的预算约为 120 ms，B 发给 C 时只剩约 90 ms。

------

## 四、如果用户提前关闭了页面呢？

现在我们把客户端的 Deadline 放宽到 2 秒。

第 40 ms，用户关闭软件详情页，客户端在另一个线程里调用 `TryCancel()`。

```cpp
ctx.TryCancel();
```

此时 B 已经完成身份校验，正在等待 C 的查询结果。

这次取消能不能传到 C，关键在于网关 B 如何创建下游调用。

### 4.1 两次独立的 RPC

```cpp
auto child = std::make_unique<grpc::ClientContext>();
child->set_deadline(std::chrono::system_clock::now() + 500ms);

return backend->Lookup(child.get(), *request, response);
```

站在网关的角度看，存在两个上下文。

```text
                         Gateway B

A ---- GetPolicy() ----> ServerContext in

                         ClientContext child ---- Lookup() ----> C
```

虽然这两个对象出现在同一个函数里，gRPC 并不知道它们之间的业务关系。

A 取消了 `GetPolicy`，B 发起的 `Lookup` 仍然会继续执行。

### 4.2 建立父子调用关系

现在只修改一行代码。`in` 是网关处理 `GetPolicy` 时收到的 `ServerContext*`。

```diff
- auto child = std::make_unique<grpc::ClientContext>();
+ auto child = grpc::ClientContext::FromServerContext(*in);
```

重新运行，比较两次实验的结果。两次都让 C 定期检查取消状态。

| 事件 | 独立创建上下文 | 继承上游上下文 |
|---|---:|---:|
| A 主动取消 | 40 ms | 40 ms |
| B 的 `Lookup` 返回 | 531 ms | 40 ms |
| C 停止工作 | 534 ms | 41 ms |

为什么只改了一行代码，后端就提前了将近半秒退出？

```text
A.TryCancel()
      |
      v
B 的入站调用被取消
      |
      |  父子调用关系
      v
B 取消正在等待的 Lookup()
      |
      v
C 感知到取消
```

打开 [FromServerContext 的实现](https://github.com/grpc/grpc/blob/v1.72.0/src/cpp/client/client_context.cc#L90-L106)，可以看到它保存了父调用的信息。继续追到 [Call::InitParent](https://github.com/grpc/grpc/blob/v1.72.0/src/core/lib/surface/call.cc#L138-L168)，重点看两个选项。

| 传播选项 | 解决的问题 |
|---|---|
| `GRPC_PROPAGATE_DEADLINE` | 创建子调用时，取父子截止时刻中较早的一个 |
| `GRPC_PROPAGATE_CANCELLATION` | 父调用提前取消时，通知仍在执行的子调用 |

这也解释了为什么单独写一句 `child->set_deadline(in->deadline())` 还不够。复制一个时间点，无法获知用户什么时候提前关闭页面。

第二课使用 Callback API，入站参数的类型为 `CallbackServerContext*`，创建子调用时使用对应的工厂函数。

```cpp
auto child = grpc::ClientContext::FromCallbackServerContext(*in);
```

异步调用时，记得让下游调用对象持有 `child`，直到调用结束。

------

## 五、服务端收到取消，工作线程就会退出吗？

回到开头那次耗时 633 ms 的查询。

实际实验中，我们用一个循环模拟后端的耗时工作。

```cpp
const auto end = std::chrono::steady_clock::now() + 600ms;

while (std::chrono::steady_clock::now() < end) {
    std::this_thread::sleep_for(5ms);
}
```

假设第 120 ms，gRPC 已经收到了取消通知。

这个 `while` 循环会退出吗？

**不会。它的退出条件只检查了时间，根本没有读取 RPC 的状态。**

现在增加一个判断。

```cpp
while (std::chrono::steady_clock::now() < end) {
    if (ctx->IsCancelled()) {
        return grpc::Status::CANCELLED;
    }

    std::this_thread::sleep_for(5ms);
}
```

重新运行开头的实验。

| 观察位置 | 循环中不检查取消 | 循环中检查取消 |
|---|---:|---:|
| A 返回 `DEADLINE_EXCEEDED` | 120 ms | 120 ms |
| C 的工作线程结束本次查询 | 633 ms | 123 ms |

客户端的体验完全一样，后端却少做了约 **510 ms** 的无效工作。

这里才是取消传播最终发挥作用的地方。

### 如果后端执行的是真实数据库查询呢？

```cpp
auto rows = db.Execute(sql);  // 在驱动内部阻塞 600 ms

if (ctx->IsCancelled()) {
    return grpc::Status::CANCELLED;
}
```

这段代码依然要等 600 ms。

线程阻塞在 `Execute()` 内部，后面的 `if` 根本没有机会执行。要让查询提前结束，还需要把剩余时间传给数据库驱动，或者使用驱动提供的查询取消接口。

**gRPC 负责通知应用取消，应用负责让正在执行的工作停下来。** 参见 [gRPC 的取消机制](https://grpc.io/docs/guides/cancellation/)。

以上两组网络对照实验使用 gRPC C++ 1.51.1，具体耗时会受线程调度影响。[查看完整实验程序及编译命令](https://github.com/lliusshijjie/ArchDesign/blob/d5c21d05b34157f6b16f48fd71e0fc7873cd1f8f/step2/week-04-grpc/day-025-deadline-cancellation/README.md#复现程序)

------

## 六、双向流中的取消与对象生命周期

还记得第二课 [10.1 节修复的问题](../day-023-bidi-reactor/code/test_reactors.cpp#L74-L106) 吗？

服务端正在发送消息，客户端恰好在此时取消。

```text
ClientReactor                        ServerReactor
      |                                    |
      |                              StartWrite(&msg)
      |                                    |
 ctx.TryCancel() --------------------> OnCancel()
      |                                    |
      |                              OnWriteDone(...)
      |                                    |
      |                              Finish(...)
      |                                    |
 OnDone(status)                        OnDone()
```

这是其中一种回调顺序。

`OnCancel()` 到来时，`msg` 可能仍被写操作使用。此时可以通知业务线程停止工作，但要等 `OnWriteDone` 归还消息后，才能释放它并调用 `Finish`。

如果 `OnWriteDone` 先到呢？同样检查是否还有写操作在途，以及是否已经调用过 `Finish`。这就是上次把两个判断放在 `maybeFinishLocked()` 入口的原因。

再把这几节课的客户端接口放在一起看。

| 客户端操作 | 含义 |
|---|---|
| `StartWritesDone()` | 我已经发完了，还要继续接收响应 |
| `TryCancel()` | 我希望提前结束整个 RPC |
| `OnReadDone(false)` | 读方向结束，无法仅凭它判断结束原因 |
| `OnDone(status)` | 整个 RPC 完成，可以检查最终状态 |

主动取消生效时，客户端通常收到 `CANCELLED`。本地截止时间先到时，通常收到 `DEADLINE_EXCEEDED`。`TryCancel()` 返回时，已提交的回调仍可能执行。客户端的外部发送者也要在停止提交操作后归还自己的 Hold，`OnDone` 才能执行。参见 [C++ Callback FAQ](https://grpc.io/docs/languages/cpp/best_practices/#callback-streaming-api)。

------

## 七、结合课程实验理解

打开 [deadline_context.cpp · waitWorkOrInterrupt](code/deadline_context.cpp#L173-L196)。

如果由我们自己封装一个可取消的等待操作，是否也需要每隔 5 ms 醒来检查一次？

对于自己管理的等待，可以直接使用条件变量。

```cpp
const auto work_done_at = Clock::now() + work_duration;
const auto wake_at = std::min(work_done_at, deadline_);

std::unique_lock<std::mutex> lk(mu_);

cv_.wait_until(lk, wake_at, [&] {
    return state_ != CallOutcome::kOk;
});
```

除了锁以外，重点看 `wait_until` 的两个参数。

- `wake_at` 决定最晚等到什么时候。工作预计在第 630 ms 完成，截止点在第 120 ms，就等到第 120 ms。
- 判断条件负责处理提前取消。另一个线程修改 `state_`，再调用 [notify_all()](code/deadline_context.cpp#L135-L156)，等待线程就可以提前返回。

在 Linux 或 WSL2 下，从仓库根目录运行。

```bash
cd step2/week-04-grpc/day-025-deadline-cancellation
cmake -S code -B build
cmake --build build --parallel
(cd build && ctest --output-on-failure)
./build/day025_deadline_cancellation all
```

这是进程内的 C++20 模拟实验，无需安装 gRPC。

| 实验 | 重点观察 |
|---|---|
| [请求发出前已过期](code/deadline_scenarios.cpp#L66-L76) | 客户端返回超时，发送次数为 0 |
| [截止时间传播](code/deadline_scenarios.cpp#L94-L136) | B 用掉 30 ms，C 只拿到约 90 ms |
| [主动取消](code/deadline_scenarios.cpp#L153-L186) | 原计划等待 1.5 秒的线程在约 40 ms 后退出，重复清理不会再次执行清理钩子 |

------

## 八、回答上一节课的思考题

一条双向流发送了 100 个请求，已经收到 80 个响应。剩下 20 个回调保存在 `pending_requests` 中。

现在只有 `request_id = 42` 超时，能不能直接调用 `TryCancel()`？

```text
ClientContext
    |
    +-- AgentService.Session
            |
            +-- request_id = 42
            +-- request_id = 43
            +-- request_id = 44
            +-- ...
```

**Deadline 和 TryCancel 作用于一次 RPC。这里的 100 条消息共用同一个 RPC。**

如果只想结束第 42 号请求的等待，就用我们之前讨论过的 `request_id` 和回调表。

假设请求 ID 在同一会话内不复用，响应处理线程和超时处理线程可以调用同一个函数。

```cpp
void Complete(uint64_t id, Result result)
{
    decltype(pending_requests)::node_type node;

    {
        std::lock_guard lock(mu_);
        node = pending_requests.extract(id);
    }

    if (node) {
        node.mapped()(result);
    }
}
```

谁先取走回调，谁负责通知调用者。假如定时器先到，迟到的响应就找不到这条记录，其余 19 个请求仍然可以正常完成。

如果像上节课那样，**整条流以 `UNAVAILABLE` 结束**，就应该关闭旧会话，持锁取走所有剩余回调，解锁后逐一通知失败。

至于能否全部重发，想象一下，服务端已经创建了软件安装任务，恰好在返回任务编号时断开连接。直接重发就可能创建第二个任务。这个问题留到 [第六课 · 重试与请求提交边界](../day-027-retry-commit-boundary/README.md) 继续讨论。

------

## 本节课总结

以后排查一次超时，建议先找到三个时间点。

```text
客户端什么时候放弃等待？       看 Deadline 和最终状态
         |
服务端什么时候感知取消？       看 OnCancel 或 IsCancelled
         |
工作线程什么时候释放资源？     看实际阻塞的那段代码
```

开头两次实验，客户端都在第 120 ms 返回。要找到那 510 ms 的差距，得看后端在哪里检查取消，什么时候真正停下工作。
