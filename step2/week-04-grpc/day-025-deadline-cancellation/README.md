# gRPC 第四课 · Deadline 与取消传播

[上一课 · 半关闭与最终状态](../day-024-half-close-and-status/README.md)　|　[Day 25 实验代码](code/)　|　[本周课程](../00-primer.md)

上一节课，我们讲了客户端如何通过 `StartWritesDone()` 告诉服务端，所有请求都已经发送完毕。

在求和实验里，服务端读完 10、20、30，发回 `sum=60`，最后调用 `Finish(OK)`。

今天我们让服务端慢一点。

慢到什么程度呢？客户端只愿意等 120 ms，服务端的一次查询却需要 600 ms。

先看两行实际运行出来的 C++ 日志。

```text
120 ms  A GetPolicy returned 4
633 ms  C work complete, cancelled=1
```

第一行，客户端在第 120 ms 已经收到 `DEADLINE_EXCEEDED`。

第二行，后端在第 633 ms 才干完活。它甚至知道自己已经被取消了。

**既然 gRPC 已经取消了这次调用，为什么服务端的代码还能继续执行 500 多毫秒？**

再看第二次运行。我只改变了后端处理取消的方式。

```text
120 ms  A GetPolicy returned 4
123 ms  C stop early
```

站在客户端的角度，两次调用花费的时间一样，拿到的错误码也一样。

站在后端的角度，第二次提前释放了一个工作线程，整整早了约 510 ms。如果这个线程还占着一条数据库连接，差别就更大了。

我们今天就从这 510 ms 讲起。

[网关如何传递取消](#五网关只改了一行代码为什么后端提前了近半秒退出) · [双向流的回调顺序](#七换回第二课的双向流取消时到底会触发哪些回调) · [课程实验](#九现在自己实现一次取消传播) · [回调表的并发处理](#十回到-sp6-的请求回调表) · [完整 C++ 实验](#复现程序)

------

## 一、先从你熟悉的异步请求说起

还记得之前讨论 SP6 软件商店时，你提到的 `req_id` 和回调表吗？

假设现在由我们自己实现一个终端 Agent。用户点开软件详情页，Agent 向管理中心查询这台机器能否安装某个软件。

```text
Agent                                      管理中心
  |                                           |
  |  pending[42] = callback                   |
  |                                           |
  |----------- 查询安装策略，id=42 ---------->|
  |                                           |
  |                                        查询数据库
  |                                           |
  |<---------- 允许安装，id=42 ---------------|
  |                                           |
  |  取出 callback，通知界面                  |
```

现在把数据库查询改成一个很慢的操作。120 ms 过去，回调依然没有执行。

如果让你给这套框架增加超时功能，你会怎么实现？

### 1.1 给等待响应的请求加一个定时器

最容易想到的办法，就是在发送请求之前启动一个定时器。

```cpp
session->Add(42, callback);

timer.After(120ms, [session] {
    session->Complete(42, Result::Timeout);
});

SendRequest(request);
```

这里用的是业务层伪代码。假设 `Complete` 会从回调表中取走这条记录，并通知调用者。

这段代码能解决界面一直等待的问题。可是我们把视角移动到服务端，再看一次。

```text
时间         Agent                               管理中心
  0 ms        |------------ 查询策略 ------------->|
              |                                    |  校验 30 ms
 30 ms        |                                    |  开始查询
              |                                    |
120 ms        |  定时器到期                        |
              |  删除 pending[42]                  |  仍在查询
              |  界面显示超时                      |
              |                                    |  仍在查询
              |                                    |
630 ms        |<----------- 允许安装 --------------|
              |  找不到 42，丢弃迟到的响应         |
```

注意第 120 ms 那一行。

客户端只是从自己的进程内存里删除了一个对象。网络上连一个字节都没有发送出去，服务端怎么会知道客户端已经放弃了？

### 1.2 如果再增加一条取消消息呢？

```text
Agent                                      管理中心
  |                                           |
  |------------ Query(42) ------------------->|
  |                                           |----> 工作线程
  |                                           |         |
  |------------ Cancel(42) ------------------>|         |  查询中
  |                                           |         |
  |                                           |-------> ?
```

现在通信线程知道请求被取消了。

但如果工作线程正阻塞在一个数据库驱动的 `Execute()` 里，通信线程收到取消消息之后，应该怎么让这个函数返回？

问题已经从网络通信进入了线程协作。

今天我们需要把下面三件事分别讲清楚。

1. **客户端在什么时刻放弃等待？** 这由 Deadline 控制。
2. **中间服务如何知道上游已经放弃？** 这涉及调用之间的取消传播。
3. **已经开始执行的 C++ 代码如何停下来？** 这需要业务代码和具体的 I/O 接口配合。

先把第 42 号查询做成一次独立的 RPC，观察 gRPC 能帮我们做到哪一步。最后再把它放回第二课的双向长流。

------

## 二、一次查询为什么会产生两个 RPC？

我们把刚才的管理中心拆开。

```text
  终端 Agent A              网关 B                   策略服务 C
+--------------+      +----------------+       +----------------+
|  软件详情页  |      |  校验终端身份  |       |  查询安装策略  |
|              |----->|                |------>|                |
|  GetPolicy() |      |  调用 Lookup() |       |  返回查询结果  |
+--------------+      +----------------+       +----------------+
```

A 只调用了一次 `GetPolicy()`。B 为了回答这个问题，又调用了一次 C 的 `Lookup()`。

我们给它们定义两个接口。

```proto
syntax = "proto3";

message Query { uint64 request_id = 1; }
message Reply { bool allowed = 1; }

service Gateway {
    rpc GetPolicy(Query) returns (Reply);
}

service Backend {
    rpc Lookup(Query) returns (Reply);
}
```

现在只看网关 B 进程里的对象。

```text
                  Gateway B
    +--------------------------------------+
    |                                      |
A --+--> GetPolicy()                       |
    |        |                             |
    |   ServerContext  in                  |
    |        |                             |
    |        |  本地处理 30 ms             |
    |        v                             |
    |   ClientContext  child               |
    |        |                             |
    |        +---------- Lookup() ---------+--> C
    |                                      |
    +--------------------------------------+
```

**同一个进程，甚至是同一个函数里，可以同时出现一个 `ServerContext` 和一个 `ClientContext`。**

对于 A，B 是服务端。对于 C，B 又变成了客户端。

你可以先记住这两个对象。后面有一组实验，只改了创建 `child` 的一行代码，C 停止工作的时间就从第 41 ms 变成了第 534 ms。

> 本文用同步一元 RPC 展示两次调用之间的关系，方便逐行追踪。第七节再切回 C++ Callback 双向流。文中的 C++ 网络日志来自 WSL2 上的 gRPC C++ 1.51.1，文末附这四种一元调用的[完整复现程序](#复现程序)。阅读上游源码时沿用课程固定版本 v1.72.0。仓库里的 [Day 25 实验](code/) 另外用 C++20 模拟时间与取消，三者会分别标明。

------

## 三、客户端到底设置了一个什么时间？

### 3.1 先看一次普通的 C++ 调用

```cpp
using namespace std::chrono_literals;

grpc::ClientContext ctx;
Query query;
Reply reply;

query.set_request_id(42);

ctx.set_deadline(std::chrono::system_clock::now() + 120ms);

grpc::Status status = gateway->GetPolicy(&ctx, query, &reply);
```

假设你第一次使用 gRPC，可能会觉得下面这种写法更自然。

```cpp
ctx.set_deadline(120ms);  // 这里只给了一个时长
```

为什么实际写法里还要加上一个 `now()`？

假设当前时刻是上午 10 点整。

```text
10:00:00.000                                      10:00:00.120
     |--------------------------------------------------|
     |                 Timeout = 120 ms                 |
     |                                                  |
   开始调用                                           Deadline
```

- `120ms` 是一段时长，回答的是“最多等多久”。
- `10:00:00.120` 是一个时间点，回答的是“最晚等到什么时候”。

在 C++ 里面，这两个概念正好对应 `std::chrono::duration` 和 `std::chrono::time_point`。

现在我们做一个小改动。把 `set_deadline` 和真正发起 RPC 的两行代码拆开。

```cpp
ctx.set_deadline(std::chrono::system_clock::now() + 120ms);

PrepareRequest();  // 假设这里用了 80 ms

auto status = gateway->GetPolicy(&ctx, query, &reply);
```

调用 `GetPolicy()` 时，究竟还剩 120 ms，还是 40 ms？

**只剩约 40 ms。** 你在第一行就已经算出了截止时刻。后面即使还没进入 gRPC，时间也一直在走。

如果需求是“从用户点击开始，120 ms 内必须给出结果”，这 80 ms 就应该计入。如果需求只限制远程查询本身，就在准备工作完成后再计算截止点。

[ClientContext::set_deadline](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/client_context.h#L247-L257) 要在发起 RPC 前设置。每次调用使用独立的 `ClientContext`。默认情况下 gRPC 不会替业务选择一个有限的等待上限，详见 [Deadlines 指南](https://grpc.io/docs/guides/deadlines/)。

### 3.2 网关能不能也给自己设置 120 ms？

假设 B 写了这样一段代码。

```cpp
grpc::Status GetPolicy(grpc::ServerContext* in,
                       const Query* query, Reply* reply) override
{
    VerifyAgent();  // 30 ms

    grpc::ClientContext child;
    child.set_deadline(std::chrono::system_clock::now() + 120ms);

    return backend->Lookup(&child, *query, reply);
}
```

先不要看源码。只要把两行 `now()` 所在的位置标到时间轴上，问题就出来了。

```text
              0          30                          120       150 ms
              |----------|----------------------------|---------|
A 等待 B      [=======================================]
B 校验        [==========]
B 等待 C                 [======================================]
                                                      |---------|
                                                      A 已经离开
```

A 在第 0 ms 加了 120 ms，B 在第 30 ms 又加了一次 120 ms。两段代码字面相同，得到的截止时刻却相差了 30 ms。

如果由你实现网关，最直接的修复就是把 A 给出的截止点也纳入计算。

```cpp
const auto now = std::chrono::system_clock::now();
const auto end = std::min(in->deadline(), now + 500ms);

if (end <= now) {
    return {grpc::StatusCode::DEADLINE_EXCEEDED, "no time left"};
}

child.set_deadline(end);
```

这里的 500 ms 是网关允许一次后端查询占用的最长时间。

```text
A 希望最晚结束的时刻        第 120 ms
B 自己允许的最晚时刻        第  30 ms + 500 ms = 第 530 ms
两者取较早者                第 120 ms

交给 C 的剩余时间            120 - 30 = 90 ms
```

再换一个数字。假设网关对这类查询限制得更严格，最多只给 50 ms。

这时 `min(120, 30 + 50) = 80`。第 80 ms 就可以停止等 C。B 还有约 40 ms 可以尝试读缓存，或者给 A 返回一条明确的错误信息。

这里暂时忽略网络和调度开销。若 B 还需要 10 ms 拼装结果、回包，就应该再给自己留出这 10 ms。

到这里我们解决了“最晚等到什么时候”。但这段代码还漏了一个情况。

**如果用户在第 40 ms 主动关掉了页面呢？**

B 复制的那个时间点仍然是 120 ms。光靠这个数字，B 无从知道用户刚刚改变了主意。

------

## 四、Deadline 是如何通过网络传递的？

先回忆第一课，一条 gRPC 消息在 HTTP/2 里是什么样子。

```text
HEADERS
    :method         POST
    :path           /Gateway/GetPolicy
    content-type    application/grpc

DATA
    [ 5 字节 gRPC 消息头 ][ Protobuf Query ]
```

我们定义的 `Query` 里只有一个 `request_id`，没有任何时间字段。

那么，B 调用 `in->deadline()` 得到的时间从哪里来？

### 4.1 如果直接传绝对时间戳，会出现什么问题？

假设 A 和 B 两台机器的时钟相差 2 秒。为方便计算，先忽略网络耗时。

```text
A 的系统时间       10:00:00.000
B 的系统时间       10:00:02.000

A 的截止点         10:00:00.120
```

如果 A 直接发送 `10:00:00.120`，B 收到后拿自己的时钟一比较，会认为这次请求已经过期了 1.88 秒。

所以 gRPC 在请求头里传递一个相对时长。

```text
A 端                                             B 端

deadline = 10:00:00.120                     now = 10:00:02.000
now      = 10:00:00.000
          |                                         |
          |  做减法                                 |
          v                                         |
    剩余 120 ms ----- grpc-timeout: 120m ---------->|
                                                    |  做加法
                                                    v
                                           deadline = 10:00:02.120
```

这就是为什么客户端 API 接收一个时间点，而抓包时看到的却是一个时长。

两端都可以使用自己的时钟。传输、编码取整和回调调度仍有开销，不能据此推断三台机器会在同一瞬间结束调用。

### 4.2 直接看真实源码里的加法和减法

打开 [metadata_batch.cc · GrpcTimeoutMetadata](https://github.com/grpc/grpc/blob/v1.72.0/src/core/call/metadata_batch.cc#L166-L185)。

在发送端的 `Encode` 里，关注这个表达式。

```cpp
Timeout::FromDuration(x - Timestamp::Now()).Encode()
```

`x` 是截止点。哪怕客户端已经排队等了 20 ms，真正编码时也会把已经消耗掉的时间扣掉。

在接收端的 `MementoToValue` 里，对应的是另一个表达式。

```cpp
Timestamp::Now() + timeout
```

沿着刚才的请求再走一遍。下面的数字为了便于阅读使用理想值。

```text
Agent A                     Gateway B                    Backend C
   |                            |                            |
   |--- HEADERS --------------->|                            |
   |    grpc-timeout: 120m      |                            |
   |--- DATA: Query{42} ------->|                            |
   |                            |                            |
   |                            |  校验 30 ms                |
   |                            |                            |
   |                            |--- HEADERS --------------->|
   |                            |    grpc-timeout: 90m       |
   |                            |--- DATA: Query{42} ------->|
```

两个 HTTP/2 请求分别有自己的 HEADERS。B 在本机创建第二次 RPC 时，会为它重新计算剩余时间。

`grpc-timeout` 最多使用 8 位数字，最后一个字符表示单位。`H / M / S` 对应小时、分钟、秒，`m / u / n` 对应毫秒、微秒、纳秒。读抓包日志时尤其注意，`90m` 是 90 毫秒，`90M` 是 90 分钟。见 [gRPC over HTTP/2 协议](https://github.com/grpc/grpc/blob/v1.72.0/doc/PROTOCOL-HTTP2.md#requests)。

------

## 五、网关只改了一行代码，为什么后端提前了近半秒退出？

现在来解决第 40 ms 用户关闭页面的问题。

这一次，为了把“主动取消”和“等到超时”分开，我们故意把 A 的截止时间放宽到 2 秒。B 的本地上限还是 500 ms。

客户端一个线程在等 `GetPolicy()`，另一个线程模拟用户关闭页面。

```cpp
grpc::ClientContext ctx;
ctx.set_deadline(std::chrono::system_clock::now() + 2s);

std::jthread closer([&ctx] {
    std::this_thread::sleep_for(40ms);
    ctx.TryCancel();
});

auto status = gateway->GetPolicy(&ctx, query, &reply);
closer.join();
```

这里让两个线程共享同一个 `ctx`。`TryCancel()` 可以跨线程调用。实验用 `join()` 保证触发取消的线程退出后再销毁上下文。

### 5.1 第一种写法，网关独立创建出站调用

```cpp
auto child = std::make_unique<grpc::ClientContext>();
child->set_deadline(std::chrono::system_clock::now() + 500ms);

auto status = backend->Lookup(child.get(), *query, reply);
```

此时 B 进程中的对象关系如下。

```text
A ---- RPC 1 ----> [ ServerContext in  ]

                   [ ClientContext child ] ---- RPC 2 ----> C
```

两个对象碰巧在同一段业务代码里。gRPC 怎么知道第二次调用是专门为第一次调用服务的？如果它是一次独立的后台缓存刷新呢？

运行文末程序的 `detached` 模式。

```text
 30 ms  C begin, remaining=500 ms
 40 ms  A TryCancel
 40 ms  A GetPolicy returned 1
531 ms  B Lookup returned 4
534 ms  C stop early
```

第 40 ms，A 的调用已经取消，状态码 1 表示 `CANCELLED`。

可 B 正阻塞在 `backend->Lookup()` 里。入站调用收到取消，并不会让这个独立的出站调用跟着结束。直到 B 自己给出的约 500 ms 用完，`Lookup()` 才返回状态码 4。

### 5.2 第二种写法，让出站 Call 继承入站 Call

只换掉第一行。

```diff
- auto child = std::make_unique<grpc::ClientContext>();
+ auto child = grpc::ClientContext::FromServerContext(*in);
```

500 ms 的设置保持不变，C 的代码也保持不变。

```text
A ---- RPC 1 ----> [ ServerContext in  ]
                           |
                           |  FromServerContext
                           v
                   [ ClientContext child ] ---- RPC 2 ----> C
```

再运行一次，选择 `cancel` 模式。

```text
31 ms  C begin, remaining=499 ms
40 ms  A TryCancel
40 ms  A GetPolicy returned 1
40 ms  B Lookup returned 1
41 ms  C stop early
```

请重点看 C 刚进入时的时间。

两次分别还剩 500 ms 和 499 ms，几乎一样。可这一次，C 只工作了约 10 ms 就退出了。

**C 本来还有将近半秒可以工作。让它提前退出的是从 A 经 B 传下来的取消通知。**

### 5.3 FromServerContext 到底做了什么？

如果让我们自己实现，可能会先写出下面这段代码。

```cpp
child->set_deadline(in->deadline());
```

复制完这个时间，父对象以后发生的任何变化，子对象都感知不到。

打开 [client_context.cc · FromInternalServerContext](https://github.com/grpc/grpc/blob/v1.72.0/src/cpp/client/client_context.cc#L90-L106)。你会发现这里还记录了父调用，关键成员叫 `propagate_from_call_`。

继续读 [call.cc · Call::InitParent](https://github.com/grpc/grpc/blob/v1.72.0/src/core/lib/surface/call.cc#L138-L168)，把它分成两部分看。

```text
                      父 Call
                         |
              +----------+----------+
              |                     |
     PROPAGATE_DEADLINE     PROPAGATE_CANCELLATION
              |                     |
       创建子调用时取 min       父调用以后被取消时
              |                通知仍活跃的子调用
              v                     v
                  子 Call
```

第一个分支解释了为什么我们在 B 写了 `now + 500ms`，开头那组 120 ms 的实验里，C 收到的时间却只有约 90 ms。合并发生在底层 Call 创建时。

第二个分支解释了刚才的 41 ms。[PropagateCancellationToChildren](https://github.com/grpc/grpc/blob/v1.72.0/src/core/lib/surface/call.cc#L215-L231) 遍历关联的子调用，向允许继承取消的子调用发出取消请求。

回到第二课使用的 Callback API，网关拿到的是 `grpc::CallbackServerContext*`，对应入口如下。

```cpp
auto child = grpc::ClientContext::FromCallbackServerContext(*in);
child->set_deadline(std::chrono::system_clock::now() + 500ms);
```

这两个工厂的[默认传播选项](https://github.com/grpc/grpc/blob/v1.72.0/include/grpc/impl/propagation_bits.h#L30-L44)都包括截止时间和取消。只有业务上确实依赖父调用的工作才应该跟随它结束。

还有一个 C++ 生命周期上的区别。同步示例里，局部变量 `child` 是一个 `unique_ptr`，等 `Lookup` 返回后才销毁它管理的上下文。改成异步下游调用时，函数返回得更早，必须让调用对象继续持有 `child`、请求和响应，直到下游完成。

------

## 六、回到开头，谁让 C 多跑了 510 ms？

我们现在已经把 A、B、C 串起来了。B 也正确使用了 `FromServerContext`。

再读一遍开头第一组实验的完整日志。

```text
 30 ms  C begin, remaining=90 ms
120 ms  A GetPolicy returned 4
121 ms  B Lookup returned 1
633 ms  C work complete, cancelled=1
```

请先看第一行。C 在第 30 ms 收到调用时，明明已经知道自己只剩 90 ms。

**所以继续修改 B 的超时配置，能解决这 510 ms 的问题吗？**

看看 C 的工作线程在干什么。

### 6.1 工作线程什么时候第一次检查取消？

下面是 `ignore` 模式中实际执行的逻辑。为了观察线程何时退出，我们用一段耗时约 600 ms 的循环模拟查询。

```cpp
const auto end = Clock::now() + 600ms;

while (Clock::now() < end) {
    std::this_thread::sleep_for(5ms);
}

reply->set_allowed(true);
Log() << "C work complete, cancelled=" << ctx->IsCancelled() << '\n';
return grpc::Status::OK;
```

如果你是操作系统的线程调度器，到了第 120 ms，你会让这个 `while` 跳出来吗？

看一下循环条件。它只检查自己的结束时刻，根本没有读 `ctx`。

```text
时间              gRPC 运行时                     C 的业务线程
 30 ms            收到 Lookup                     进入 while
                      |                              |
                      |                           sleep_for(5ms)
                      |                              |
120 ms            调用被取消                         |
                  记录取消状态                     sleep_for(5ms)
                      |                              |
                      |                           sleep_for(5ms)
                      |                              |
633 ms                |                           退出 while
                      |<-------------------------- IsCancelled()
                      |--------------------------> true
```

日志里的 `cancelled=1` 只能证明第 633 ms 检查时已经取消。**它没有告诉我们取消在第几毫秒发生。**

此时即使 C 的处理函数返回了 `Status::OK`，也无法改变 A 已经收到的 `DEADLINE_EXCEEDED`。

### 6.2 把检查移到真正执行工作的地方

现在只在循环内部增加一个判断。

```cpp
const auto end = Clock::now() + 600ms;

while (Clock::now() < end) {
    if (ctx->IsCancelled()) {
        Log() << "C stop early\n";
        return grpc::Status::CANCELLED;
    }

    std::this_thread::sleep_for(5ms);
}
```

运行 `check` 模式。

```text
 31 ms  C begin, remaining=89 ms
120 ms  A GetPolicy returned 4
121 ms  B Lookup returned 1
123 ms  C stop early
```

现在我们能解释两组日志的区别了。

```text
                  30       120 123                                  633 ms
                   |         |  |                                      |
A 等待响应    [==============]
C 忽略取消          [===================================================]
C 检查取消          [===========]
                                |<--------------- 510 ms ------------->|
```

这里 5 ms 是实验中每轮工作的粒度。实际项目里，你可能每扫描完一批文件、每处理完一页记录，就有一次自然的检查机会。粒度越粗，任务感知取消的延迟就可能越大。

### 6.3 如果数据库驱动一次就阻塞 600 ms 呢？

现在把循环替换成实际项目中常见的调用。

```cpp
if (ctx->IsCancelled()) {
    return grpc::Status::CANCELLED;
}

auto rows = db.Execute(sql);  // 进入驱动后阻塞 600 ms

if (ctx->IsCancelled()) {
    return grpc::Status::CANCELLED;
}
```

前后各检查一次，还有没有刚才的效果？

假设第 30 ms 进入 `Execute()`，第 120 ms 发生取消。第二个 `if` 最早也要等到 `Execute()` 返回才有机会执行。

这时要继续往下追一层，看看等待发生在哪里。

| 正在执行什么 | 可以怎样停止 |
|---|---|
| 线程池里尚未开始的任务 | 从队列中撤销，或取出后先检查停止标志 |
| 正在扫描大量文件 | 分批检查停止标志，及时退出并释放句柄 |
| 自己写的条件变量等待 | 将取消状态加入等待谓词，取消时通知等待者 |
| 阻塞在数据库驱动内部 | 将剩余时间传给查询超时接口，或使用驱动支持的取消操作 |

最后一种尤其需要注意。请求驱动取消之后，要确认执行线程已经停止使用连接，才能把它归还连接池。否则另一个业务线程可能拿到一条仍在执行旧查询的连接。

这就是 [gRPC Cancellation 指南](https://grpc.io/docs/guides/cancellation/) 要求应用配合停止工作的原因。同步和 Callback 服务端可以在上下文有效期间调用 [IsCancelled()](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/server_context.h#L176-L187)。传统 CompletionQueue 异步服务端要等 `AsyncNotifyWhenDone` 对应的完成通知到达后再检查。

------

## 七、换回第二课的双向流，取消时到底会触发哪些回调？

前面用同步调用，是为了让你能直接看到哪一行代码阻塞，哪一行代码返回。

现在把客户端换回我们熟悉的 `ClientBidiReactor`。客户端收到第一条回复之后，再次发起读取。

```cpp
void OnReadDone(bool ok) override
{
    if (!ok) {
        return;
    }

    HandleResponse(response_);
    StartRead(&response_);
}
```

假设服务端暂时没有后续消息。

```text
ClientReactor                            ServerReactor
      |                                        |
      |----------- 第一条请求 ---------------->|
      |<---------- 第一条响应 -----------------|
      |                                        |
OnReadDone(true)                               |
StartRead()                              StartRead()
      |                                        |
      |          双方都在等待下一条消息        |
```

第 120 ms 到了，客户端业务线程没有在 `GetPolicy()` 上阻塞，也没有一个线程不断地执行 `if (now >= deadline)`。

**那谁来发现时间到了？**

### 7.1 调用开始时，gRPC 已经安排了一个定时任务

打开 [call.cc · Call::UpdateDeadline 和 Call::Run](https://github.com/grpc/grpc/blob/v1.72.0/src/core/lib/surface/call.cc#L314-L358)。读这个函数时先忽略引用计数，只看下面的控制流。

```text
                 UpdateDeadline(deadline)
                            |
                  截止点已经过去了吗？
                     /              \
                   是                否
                   |                 |
                   |        EventEngine::RunAfter(...)
                   |                 |
                   |             定时任务到期
                   |                 |
                   |             Call::Run()
                   |                 |
                   +--------+--------+
                            |
              CancelWithError(DEADLINE_EXCEEDED)
```

图中省略了已有定时任务的更新和撤销。正常结束时，Core 也有相应的 `ResetDeadline` 路径。

而用户提前关闭页面，走的是另一个入口。

```text
业务线程
    |
ClientContext::TryCancel()
    |
grpc_call_cancel()
    |
CancelWithError(CANCELLED)
```

[TryCancel 的实现](https://github.com/grpc/grpc/blob/v1.72.0/src/cpp/client/client_context.cc#L139-L147) 还处理了一个细节。如果此时底层 Call 尚未绑定，先记住取消请求，等绑定时再处理。

两个入口都可以结束正在等待的读操作。所以你在客户端可能看到完全相同的一行回调。

```cpp
OnReadDone(false);
```

只看这个 `false`，你能判断是服务端正常结束、用户主动离开，还是截止时间到了吗？

我们上一课为什么一直强调要看 `OnDone(status)`，到这里就很清楚了。

### 7.2 一次真实的异步回调记录

我们做一个小实验。

客户端有一个外部发送者。按照第二课的做法，在 `StartCall()` 之前为它调用一次 `AddHold()`。当读方向结束后，故意让发送者晚 50 ms 才退出，并在退出时调用 `RemoveHold()`。

服务端收到一条请求，回复一条消息，随后双方继续等待。下面是一次 C++ Callback 回环实验的事件顺序，省略了开始阶段的写完成日志。

```text
时间        客户端 A                            服务端 S
  0 ms      OnReadDone(true)
            StartRead()                         StartRead()
                 |                                   |
120 ms      OnReadDone(false)                   OnReadDone(false)
                                                Finish(...)
                                                OnCancel()
121 ms                                          OnDone()
                 |
                 |  外部发送者仍持有一个 Hold
                 |
170 ms      RemoveHold()
170 ms      OnDone(DEADLINE_EXCEEDED)
```

这张图里有两处容易误判的地方。

**第一处，设置了 120 ms 的 Deadline，为什么第 170 ms 才进入 `OnDone`？**

第 120 ms 读操作已经结束。此时框架仍要等待外部发送者确认它不会再发起操作。实验故意保留了一个 Hold，直到第 170 ms 才归还。

打开 [client_callback.h · AddHold 与 RemoveHold](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/client_callback.h#L530-L535)，再看 [MaybeFinish](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/client_callback.h#L583-L605)。

```text
                   客户端 Reactor

    最终状态到达 ------------------+
    已提交的读写回调执行结束 ------+----> 最后一个计数归还 ----> OnDone
    外部发送者 RemoveHold() -------+
```

如果你把 `RemoveHold()` 写在 `OnDone()` 里面，试着沿这条线推演一下。

```text
OnDone 等待最后一个 Hold 归还
              ^
              |
RemoveHold 等待进入 OnDone 才执行
```

这就是一个永远无法满足的等待关系。外部生产者应该在它确定不会再发起操作时归还自己的 Hold，正常、取消和错误路径都要覆盖。

**第二处，服务端为什么先调用 `Finish`，随后才进入 `OnCancel`？**

这次实验里，服务端先在 `OnReadDone(false)` 发现读结束。此时没有普通写在途，示例就调用了 `Finish`。取消通知随后才被调度执行。

换一次调度，`OnCancel` 可以先到，甚至与读写回调并发。`Finish` 与取消竞争时，也可能观察不到 `OnCancel`。所以不要把上图的具体顺序写进状态机。

### 7.3 还记得第二课修过的 10.1 吗？

上面那次实验，服务端的写已经完成了。现在把取消时间往前挪一点。

```text
                  ServerReactor

           StartWrite(&queue.front())
                        |
                        |  消息仍在使用中
                        |
                    OnCancel()
                        |
                        |  现在可以清空 queue 吗？
                        |  可以立即 Finish 吗？
                        |
                   OnWriteDone(...)
                        |
                 这条消息可以释放
```

这里有两个限制。清空队列会破坏正在使用的消息对象，而 `Finish` 也占用写方向，因此普通写还没完成时不能发起它。

再打开第二课的 [maybeFinishLocked()](../day-023-bidi-reactor/code/test_reactors.cpp#L97-L106)。把状态值代进去看。

```text
回调                         cancelled_   write_in_flight_   finish_called_
StartWrite 后                   false           true              false
OnCancel 进入后                  true           true              false
OnWriteDone 归还消息后           true           false             false
调用 Finish 后                   true           false             true
```

这张表解释了为什么修复时要把 `write_in_flight_` 的判断移到最前面。无论哪个回调先到，都要遵守同一个写方向约束。

服务端即使收到 `OnCancel`，也要确保最终调用过一次 `Finish`。已经调用过就不要再调。回调中不要阻塞等待工作线程退出。若线程池任务还持有 Reactor 裸指针，必须另外保证任务退出或安全解除引用，gRPC 无法替你追踪这些指针。

可以对照 [C++ Callback FAQ 第 17–24 问](https://grpc.io/docs/languages/cpp/best_practices/#callback-streaming-api) 和 [客户端 TryCancel 契约](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/client_context.h#L347-L360)。`TryCancel()` 是尽力取消，已经完成的调用可能仍返回成功，已提交的回调也需要正常处理。

------

## 八、同一条调用链上，为什么 A 报超时，B 却报取消？

我们还有一处日志没解释。

```text
120 ms  A GetPolicy returned 4
121 ms  B Lookup returned 1
```

如果你在排查线上问题，很容易怀疑 B 把错误码传错了。

先把两个返回值标到图上。

```text
         A                           B                          C
    GetPolicy() -----------> GetPolicy 的处理函数
       返回 4                         |
                                      +--- Lookup() ---------> Lookup 的处理函数
                                             返回 1
```

A 打印的是第一段 RPC 的客户端结果。B 打印的是它作为第二段 RPC 的客户端，等待 C 时得到的结果。

到了第 120 ms 左右，B 的出站调用可能同时面临两件事。

```text
上游 A 取消，B 收到通知 ------> 取消关联的 Lookup ----+
                                                      |
                                                      +--> B 的 Lookup 返回
                                                      |
Lookup 自己的截止点到了 ------> 本地定时任务触发 -----+
```

前一条路径先结束这次子调用，B 可能观察到 `CANCELLED`。后一条先结束，B 可能观察到 `DEADLINE_EXCEEDED`。在同一个 `check` 模式中，实际运行时这两种结果都出现过。仅凭两行时间精度为毫秒的日志，无法还原所有线程的执行顺序。

### 8.1 抓到一个 RST_STREAM，能分辨用户取消和超时吗？

回忆第三课，客户端主动半关闭时，HTTP/2 用 `END_STREAM` 表示当前方向的数据已经发完。

如果这时已经不想继续整个调用，客户端可以对一条已经打开的流发送 `RST_STREAM`。

```text
正常半关闭                              取消一条活动流

Client              Server              Client              Server
  |--- END_STREAM --->|                   |                   |
  |                   |                   |--- RST_STREAM --->|
  |<----- DATA -------|                   |    CANCEL (8)     |
  |<---- Trailers ----|                   X                   X
```

下面是另一组独立的 HTTP/2 抓帧记录。使用 `grpcio 1.72.0` 在一条本机明文 TCP 连接上连续调用三次双向流 `/AgentService/Session`。三次都先收到了一条 `pong`。

| Stream ID | 客户端随后做什么 | 客户端发出的帧 | 本地最终状态 |
|---|---|---|---|
| 1 | 等到 120 ms 的总预算耗尽 | `RST_STREAM(CANCEL)` | `DEADLINE_EXCEEDED` |
| 3 | 收到回复后约 40 ms 主动取消 | `RST_STREAM(CANCEL)` | `CANCELLED` |
| 5 | 正常停止写入，继续读完响应 | `DATA + END_STREAM` | `OK` |

把最后一列遮住。只看前两条流的复位帧，你没办法判断哪一次是用户关了页面。

再看第三行。刚才取消了两次，为什么还能继续通信？因为复位帧指定了 Stream ID。底层连接仍然可用，下一次调用可以继续复用。

这里有两个容易混淆的数字。HTTP/2 把 `CANCEL` 编成 8，gRPC 把 `CANCELLED` 编成 1。查日志前先确认打印的是哪套状态码。可对照 [HTTP/2 错误映射](https://github.com/grpc/grpc/blob/v1.72.0/doc/PROTOCOL-HTTP2.md#errors) 和 [gRPC 状态码](https://grpc.io/docs/guides/status-codes/)。

还有一个例外。如果请求头都没发出去，本地就已经过期了，线上可能一帧也抓不到。[chttp2 发送复位帧前的判断](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/chttp2_transport.cc#L2159-L2176)专门处理了这种情况。

------

## 九、现在自己实现一次取消传播

前面我们一直在使用 gRPC。现在把它拿掉，假设让我们用 C++ 的线程、互斥锁和条件变量来实现今天的功能。

这正是 [Day 25 课程实验](code/) 做的事情。它运行在一个进程里，方便你直接给调用上下文打断点。这里没有真实 Socket，也没有独立运行的 gRPC 定时器。

在 Linux 或 WSL2 中，从仓库根目录运行。

```bash
cd step2/week-04-grpc/day-025-deadline-cancellation
cmake -S code -B build
cmake --build build --parallel
(cd build && ctest --output-on-failure)
./build/day025_deadline_cancellation all
```

### 9.1 已经过期的请求，还会发送吗？

单独运行第一个场景。

```bash
./build/day025_deadline_cancellation timeout-header
```

打开 [deadline_scenarios.cpp 第 66 行](code/deadline_scenarios.cpp#L66-L76)。这里故意构造了一个在 5 ms 之前就已经到期的调用。

```cpp
auto expired_ctx = CallContext::createRoot("client-A", std::chrono::milliseconds(-5));

int wire_requests_sent = 0;
CallOutcome outcome = expired_ctx->checkStatus();

if (outcome == CallOutcome::kOk) {
    ++wire_requests_sent;
}
```

运行结果中，重点看这两行。

```text
[grpc-timeout] input=150000000ns -> wire=150000u
[short-circuit] status=DEADLINE_EXCEEDED wire_requests_sent=0
```

第一行为什么没有直接输出 `150m`？

读 [encodeGrpcTimeout](code/deadline_context.cpp#L18-L49)。实验从纳秒开始尝试，`150000000` 有 9 位，放不下。换成微秒之后，`150000` 只有 6 位，能放下了。

这是教学编码器选择单位的方法。真实 [gRPC Core 编码器](https://github.com/grpc/grpc/blob/v1.72.0/src/core/lib/transport/timeout_encoding.cc#L159-L174) 有自己的精度与取整规则。前面的真实抓帧实验设置 120 ms，其中一次请求头实际为 `122m`。验证时应关注预算含义和允许的误差。

第二行更重要。实验里的发送计数器为 0。客户端能观察到一次超时，服务端完全可能没有这次请求的记录。

### 9.2 为什么 600 ms 的工作只等了约 90 ms？

```bash
./build/day025_deadline_cancellation deadline-propagation
```

一次实际运行会打印类似下面的日志。`89860586n` 约等于 89.86 ms，括号里是截去小数后的毫秒值。

```text
[budget] wire_A->B=120000u wire_B->C=89860586n (89ms) elapsed=120ms C_status=DEADLINE_EXCEEDED cleanups=3
```

从 [场景二](code/deadline_scenarios.cpp#L94-L121) 顺着代码进入 [deriveChild](code/deadline_context.cpp#L99-L128)，再进入 [waitWorkOrInterrupt](code/deadline_context.cpp#L173-L196)。

如果只看一个函数，我建议你仔细读最后这个函数。

```cpp
const TimePoint work_done_at = Clock::now() + work_duration;
const TimePoint wake_at = std::min(work_done_at, deadline_);

std::unique_lock<std::mutex> lk(mu_);
cv_.wait_until(lk, wake_at, [&]() {
    return state_ != CallOutcome::kOk;
});
```

这段代码省略了等待前后的状态判断。我们把 C 进入等待时的值代进去。

```text
Clock::now()         第  30 ms
work_duration          600 ms
work_done_at         第 630 ms
deadline_            第 120 ms
wake_at              第 120 ms
```

你可能会问，**既然 `wait_until` 已经指定了第 120 ms，为什么还需要后面的 Lambda？**

如果没有人取消，等待到第 120 ms 就可以了。

但如果第 40 ms 用户关掉页面，线程就需要提前醒来。另一个线程在锁内修改 `state_`，再调用 `notify_all()`。等待线程重新拿到锁，发现谓词已经满足，就可以直接返回。

反过来，如果刚好在等待线程进入 `wait_until` 之前就已经完成了取消呢？

谓词会先检查一次状态。即使这次通知发生得早，持久保存下来的取消状态仍然能让等待线程直接返回。这是条件变量设计里非常重要的一点。

场景二中，C 等到了自身截止点，B 随后通过 `checkStatus()` 观察自己的状态。可以在 [第 127 行的断言](code/deadline_scenarios.cpp#L127-L131) 看到清理顺序。

```text
C:abort-query
       |
C:release-db-conn
       |
B:release-slot
```

### 9.3 如果是另一个线程发起取消呢？

```bash
./build/day025_deadline_cancellation cancel-propagation
```

[第三个场景](code/deadline_scenarios.cpp#L153-L182) 里真的创建了一个工作线程。它计划等待 1.5 秒，总截止时间是 2 秒。

```text
主线程                                         工作线程
   |                                               |
   |                                      C.waitWorkOrInterrupt(1500ms)
   |                                               |
   |                                           wait_until
   |                                               |
   |  40 ms 后                                     |
   |                                               |
A.cancel()                                         |
   +-- B.propagateCancel()                         |
         +-- C.propagateCancel()                   |
               +-- 修改 C.state_                   |
               +-- C.cv_.notify_all() ------------>|
                                                   |
                                             返回 CANCELLED
```

本次运行时，工作线程在约 40 ms 后返回。清理计数为 3，分别对应 C 关闭游标、释放锁和 B 清理网关资源。

```text
[explicit cancel] elapsed=40ms C_status=CANCELLED cleanups=3
```

再看 [propagateCancel](code/deadline_context.cpp#L135-L156)，有两个很值得学习的 C++ 设计细节。

**为什么 `children_` 存的是 `weak_ptr`，取消时又要临时转成 `shared_ptr`？**

```text
平时      parent  ----- weak_ptr -----> child
                                          ^
取消时    live_children -- shared_ptr ----+
```

平时，父调用只需要知道有哪些子调用。一个已经完成的子调用，没有必要因为父调用还活着就一直留在内存里。

开始传播时，父调用需要解锁，然后逐个访问子对象。如果只保存裸指针，子调用可能在解锁之后被另一个线程销毁。临时提升成 `shared_ptr`，正好覆盖了这段访问时间。

**为什么先从锁里拿出清理函数，再执行它们？**

读 [runCleanupsOnce](code/deadline_context.cpp#L214-L229)。

```cpp
{
    std::lock_guard<std::mutex> lk(mu_);
    if (cleanups_ran_) {
        return;
    }
    cleanups_ran_ = true;
    to_run.swap(cleanups_);
}

for (auto it = to_run.rbegin(); it != to_run.rend(); ++it) {
    (*it)();
}
```

如果清理函数又调用了需要 `mu_` 的接口，持锁执行它就可能让当前线程等自己释放锁。这里先在锁内确定由谁负责清理，再在锁外逆序执行。重复调用不会把同一批资源再释放一次。

还有一个很容易读漏的地方。第三个场景里，C 的清理函数由调用 `cancel()` 的主线程触发。它们与刚被唤醒的工作线程可能同时运行。实验只记录清理日志，真实项目里不能把 `notify_all()` 当作“工作线程已经不再使用数据库连接”的证明。

------

## 十、回到 SP6 的请求回调表

现在再看第三课最后的那道题。

一条双向长流上发出了 100 个业务请求，收到了 80 个响应，还有 20 个回调保存在 `pending_requests` 里。假设每个业务请求只需要一条最终回复。

其中，第 42 号请求已经等了 120 ms。

### 10.1 能不能直接对它调用 TryCancel？

先看看这个请求属于谁。

```text
TCP connection
    |
    +-- Stream 1   AgentService.Session     ClientContext A
    |       |
    |       +-- request_id = 42             查询软件详情
    |       +-- request_id = 43             查询策略
    |       +-- request_id = 44             上报任务结果
    |       +-- ...
    |
    +-- Stream 3   Gateway.GetPolicy        ClientContext B
```

如果对 `ClientContext A` 调用 `TryCancel()`，你告诉 gRPC 的是“请取消 Session”。这个接口甚至没有一个参数可以让你填入 42。

同样，如果你给 `Session` 设置了一个 120 ms 的截止时间，第 119 ms 才写入的第 43 号请求，也只剩约 1 ms。每次 `StartWrite()` 都不会重置整条流的截止点。

**你要取消到哪一层，就得在那一层找到能唯一标识这次操作的对象。**

| 业务意图 | 应该操作什么 |
|---|---|
| 整个 Session 不再需要 | 对这个 RPC 的 `ClientContext` 调用 `TryCancel()` |
| 只有 42 的调用者不愿再等 | 业务定时器取走 `pending[42]`，通知超时 |
| 还希望服务端停止计算 42 | 协议中增加 `Cancel(42)`，由服务端找到对应任务并请求停止 |
| 每条查询都需要独立的 gRPC 截止点 | 可以给每次查询使用独立 RPC，复用同一个 Channel |

### 10.2 响应和超时同时到达，回调会不会执行两次？

假设在第 120 ms，两个线程几乎同时进入下面的逻辑。

```text
gRPC 回调线程                             业务定时器线程
     |                                        |
收到 Response(42)                         Timer(42) 到期
     |                                        |
查找 pending[42]                         查找 pending[42]
     |                                        |
准备通知成功                              准备通知超时
```

即使你给 `Find()` 和 `Erase()` 分别加锁，两个线程仍然可能在删除前各拿到一份回调。

从使用者角度看，其实只需要一个操作。

**谁先从表里取走这个回调，谁负责完成这次请求。**

用 C++17 的 `unordered_map::extract` 就可以表达这个意思。

```cpp
Table::node_type node;
{
    std::lock_guard lock(mu_);
    node = callbacks_.extract(id);
}

if (node) {
    node.mapped()(result);
}
```

注意取走记录和执行业务回调之间那对大括号。回调可能重新发送请求，甚至关闭整个会话。执行它时，表的锁已经释放了。

假设这次是定时器先拿到了锁。

```text
时刻          操作                                 表中剩余
119 ms        等待响应                                20
120 ms        定时器取走 42，通知 Timeout               19
121 ms        迟到的 Response(42) 找不到记录            19
125 ms        Response(43) 成功完成                     18
130 ms        长流断开，取走剩余回调                     0
```

第 43 号请求仍然收到了自己的结果。这里就能看到只超时一条消息的意义。

<details>
<summary>展开完整的回调表示例，看看单条超时和整条流关闭如何共用同一把锁</summary>

```cpp
#include <cstdint>
#include <functional>
#include <mutex>
#include <unordered_map>
#include <utility>

enum class Result { Reply, Timeout, StreamClosed };

class Pending {
    using Id = std::uint64_t;
    using Callback = std::function<void(Result)>;
    using Table = std::unordered_map<Id, Callback>;

    std::mutex mu_;
    Table callbacks_;
    bool closed_ = false;

public:
    bool Add(Id id, Callback cb)
    {
        std::lock_guard lock(mu_);
        return !closed_ && cb && callbacks_.try_emplace(id, std::move(cb)).second;
    }

    void Complete(Id id, Result result)
    {
        Table::node_type node;
        {
            std::lock_guard lock(mu_);
            node = callbacks_.extract(id);
        }
        if (node) {
            node.mapped()(result);
        }
    }

    void Close()
    {
        Table remaining;
        {
            std::lock_guard lock(mu_);
            closed_ = true;
            remaining.swap(callbacks_);
        }
        for (auto& entry : remaining) {
            entry.second(Result::StreamClosed);
        }
    }
};
```

这里假设一个会话内的 ID 不复用，回调有效、短小且不抛异常。`Add` 返回 `false` 时不发送请求。示例只保留完成原因，省略响应正文、实际定时器和错误详情。若业务回调耗时，应将已经取出的回调交给业务执行器。

</details>

### 10.3 如果整条流突然返回 UNAVAILABLE 呢？

现在回到原题，假设断流的瞬间还有完整的 20 条记录。

```text
ClientReactor::OnDone(UNAVAILABLE)
         |
         +-- 锁内关闭旧表，不再接收新请求
         +-- 一次交换，取走剩余 20 个回调
         |
       释放锁
         |
         +-- 撤销相关定时器
         +-- 逐一通知调用方，保留实际错误信息
```

已经完成的 80 条不再碰。新连接使用新的会话对象，旧计时器只持有旧会话的弱引用。否则，旧连接的 `Timer(42)` 可能误删新连接刚登记的 `42`。

还有最后一个问题，重连后把剩余 20 条全部重新发送行不行？

假设其中一条是创建软件安装任务。

```text
Agent                                        管理中心
  |                                             |
  |-------- 创建安装任务，request_id=42 ------->|
  |                                             |  写入数据库成功
  |                                             |  生成 task_id=9527
  |                 连接中断                    |
  |            X <---------- 创建成功 ----------|
  |                                             |
  |-------- 重连后再次创建 -------------------->|
  |                                             |  会不会又生成一个任务？
```

`extract` 能保证本地只有一个线程取到原来的回调。它无法告诉管理中心，数据库里是否已经创建过这项任务。

如果要安全重试创建操作，可以让服务端识别跨重连保持不变的业务幂等键，或者先按原业务标识查询执行结果。读请求也要先看还有没有剩余时间。

这正是后面 [Day 27 · 重试与请求提交边界](../day-027-retry-commit-boundary/code/) 要继续研究的问题。

------

## 十一、本节课总结

把今天的内容放回前三节课的通信框架里。

```text
业务层       pending[42] 超时               只结束一个业务请求的等待
                      |
RPC 层       ClientContext / Deadline       决定整次 RPC 还能等多久
                      |
传输层       grpc-timeout / RST_STREAM      告知对端时间预算或复位流
                      |
服务端       IsCancelled() / OnCancel()     感知调用已经取消
                      |
业务任务     停止计算 / 中断 I/O             确认资源不再被使用
                      |
生命周期     Finish / OnDone / Hold          各端分别完成清理
```

图中列的是各层的职责。第 42 号业务消息超时是否要继续向下传播，由你的业务协议决定。

以后再遇到“明明设置了超时，程序怎么还没有结束”，先找出**到底是哪一个动作还没有结束**。

| 你观察到的现象 | 我会先检查的地方 |
|---|---|
| A 只给 120 ms，C 到手却还有 500 ms | B 创建出站上下文的那一行 |
| A 在第 40 ms 取消，C 却等到自己的截止点 | B 的出站 Call 有没有继承取消 |
| C 只剩 90 ms，实际仍干了 600 ms | 真正阻塞的函数能否中断，工作线程何时检查取消 |
| 读在第 120 ms 结束，`OnDone` 却迟迟不来 | 尚未返回的回调，外部生产者是否归还所有 Hold |
| 只有一个请求超时，整条长流都断了 | 是否把消息级超时绑定到了 Session 的 `ClientContext` |

### 最后给你留一道排查题

假设有一个终端 Agent，服务端持续向它推送软件列表。起初每次 `StartWrite()` 很快就会触发 `OnWriteDone(true)`。

后来客户端把收到的数据交给一个很慢的模块处理，长时间没有再次调用 `StartRead()`。

服务端的网络连接还在，Deadline 也没到，为什么它的某一次 `OnWriteDone` 却迟迟没有回来？

要回答这个问题，我们就得进入下一课的 [HTTP/2 流量控制](../day-026-stream-flow-control/code/)。

------

## 复现程序

<details>
<summary>展开四组 C++ 网络实验的完整程序与编译命令。只运行第九节的课程实验可以跳过这里。</summary>

程序在同一个进程里启动两个真实的 gRPC Server，各自监听一个本机回环端口。A → B 和 B → C 都经过网络栈。C 用一段循环模拟耗时计算，没有连接真实数据库。

本次验证使用 Ubuntu 24.04、GCC 13.3、gRPC C++ 1.51.1 和 Protobuf 3.21.12。需要 C++20 编译器、`protoc`、`grpc_cpp_plugin`、`pkg-config` 以及匹配的 gRPC++ 和 Protobuf 开发库。

在空目录中，把第二节的协议保存为 `policy.proto`，把下面的代码保存为 `demo.cc`。

```cpp
#include "policy.grpc.pb.h"
#include <grpcpp/grpcpp.h>

#include <atomic>
#include <chrono>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <syncstream>
#include <thread>

using namespace std::chrono;
using Clock = steady_clock;
using Wall = system_clock;
using grpc::ClientContext;
using grpc::ServerContext;
using grpc::Status;

std::atomic<Clock::time_point> start;

auto Log() {
    auto ms = duration_cast<milliseconds>(Clock::now() - start.load()).count();
    std::osyncstream out(std::cout);
    out << ms << " ms  ";
    return out;
}

struct BackendImpl final : Backend::Service {
    bool check_cancel = true;

    Status Lookup(ServerContext* ctx, const Query*, Reply* reply) override {
        const auto left = duration_cast<milliseconds>(ctx->deadline() - Wall::now());
        Log() << "C begin, remaining=" << left.count() << " ms\n";
        const auto end = Clock::now() + 600ms;
        while (Clock::now() < end) {
            if (check_cancel && ctx->IsCancelled()) {
                Log() << "C stop early\n";
                return Status::CANCELLED;
            }
            std::this_thread::sleep_for(5ms);
        }
        reply->set_allowed(true);
        Log() << "C work complete, cancelled=" << ctx->IsCancelled() << '\n';
        return Status::OK;
    }
};

struct GatewayImpl final : Gateway::Service {
    std::unique_ptr<Backend::Stub> backend;
    bool inherit = true;

    Status GetPolicy(ServerContext* in, const Query* q, Reply* reply) override {
        std::this_thread::sleep_for(30ms);
        auto child = inherit ? ClientContext::FromServerContext(*in)
                             : std::make_unique<ClientContext>();
        child->set_deadline(Wall::now() + 500ms);
        auto status = backend->Lookup(child.get(), *q, reply);
        Log() << "B Lookup returned " << status.error_code() << '\n';
        return status;
    }
};

std::unique_ptr<grpc::Server> Serve(grpc::Service& service,
                                    std::shared_ptr<grpc::Channel>& channel) {
    int port = 0;
    grpc::ServerBuilder builder;
    builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &port);
    builder.RegisterService(&service);
    auto server = builder.BuildAndStart();
    if (!server) throw std::runtime_error("server failed");
    channel = grpc::CreateChannel("127.0.0.1:" + std::to_string(port),
                                  grpc::InsecureChannelCredentials());
    if (!channel->WaitForConnected(Wall::now() + 3s))
        throw std::runtime_error("channel not ready");
    return server;
}

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "check";
    const bool leave = mode == "cancel" || mode == "detached";
    if (!leave && mode != "ignore" && mode != "check") return 2;
    BackendImpl c;
    c.check_cancel = mode != "ignore";
    GatewayImpl b;
    b.inherit = mode != "detached";
    std::shared_ptr<grpc::Channel> bc, ab;
    auto server_c = Serve(c, bc);
    b.backend = Backend::NewStub(bc);
    auto server_b = Serve(b, ab);
    auto gateway = Gateway::NewStub(ab);

    ClientContext ctx;
    Query query;
    query.set_request_id(42);
    Reply reply;
    start.store(Clock::now());
    ctx.set_deadline(Wall::now() + (leave ? 2s : 120ms));
    std::jthread closer;
    if (leave) {
        closer = std::jthread([&ctx] {
            std::this_thread::sleep_for(40ms);
            Log() << "A TryCancel\n";
            ctx.TryCancel();
        });
    }
    auto status = gateway->GetPolicy(&ctx, query, &reply);
    Log() << "A GetPolicy returned " << status.error_code() << '\n';
    if (closer.joinable()) closer.join();
    server_b->Shutdown();
    server_c->Shutdown();
}
```

编译并分别运行四次。

```bash
protoc --cpp_out=. --grpc_out=. \
  --plugin=protoc-gen-grpc="$(command -v grpc_cpp_plugin)" policy.proto

g++ -std=c++20 -O0 -pthread demo.cc policy.pb.cc policy.grpc.pb.cc \
  $(pkg-config --cflags --libs grpc++ protobuf) -o demo

./demo ignore
./demo check
./demo detached
./demo cancel
```

| 模式 | A 的行为 | B 关联父调用 | C 主动检查取消 |
|---|---|---|---|
| `ignore` | 120 ms 到期 | 是 | 否 |
| `check` | 120 ms 到期 | 是 | 是 |
| `detached` | 2 秒预算，约 40 ms 主动取消 | 否 | 是 |
| `cancel` | 2 秒预算，约 40 ms 主动取消 | 是 | 是 |

程序先等两条 Channel 就绪，再开始计时。对比前两次运行时，观察 C 何时退出。对比后两次运行时，观察 B 的 `Lookup` 何时返回。机器负载会影响具体数字与打印顺序。最后的 `Shutdown()` 等待服务端退出，因此整个进程的运行时间可以长于客户端的调用时间。

这个程序对应一元调用实验。第七节的双向流 Hold 记录和第八节的 HTTP/2 抓帧记录来自另外两组对照实验。

</details>
