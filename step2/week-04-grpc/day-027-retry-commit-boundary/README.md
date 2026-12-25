# gRPC 第六课 · 重试与请求提交边界

对应实验 [Day 27 · Retry and Commit Boundary](code/)

第四课最后，我们留下了一个问题。

Agent 请求服务端创建软件安装任务。服务端已经把任务写进数据库，恰好在返回任务编号时连接断了。

```text
Agent                                      Server
  |                                           |
  |---- CreateInstallTask(request_id=42) ----->|
  |                                           |  创建任务 1001
  |                连接中断                    |
  |<------------------ X ------ task_id=1001 -|
  |                                           |
  |     UNAVAILABLE                           |
```

如果再发一次，会不会多创建一个安装任务？

先把这个问题放在一边。我们换成第五课那个只读的 `List()` 接口，看看 **gRPC 到底在什么情况下会帮我们重发请求。**

------

## 一、只多了一行代码，为什么就不重试了？

我们让服务端前两次查询都返回 `UNAVAILABLE`，第三次才返回软件列表。客户端已经为这个方法配置了重试策略，最多尝试 4 次。

客户端的业务代码只调用了一次 `List()`。

```cpp
auto reader = stub->List(&ctx, query);

Batch batch;
while (reader->Read(&batch)) {
    // 处理这一批软件信息
}

auto status = reader->Finish();
```

服务端在查询失败时直接返回。

```cpp
if (attempt < 3) {
    return {grpc::StatusCode::UNAVAILABLE, "busy"};
}
```

下面是一次真实的 gRPC C++ 1.51.1 本机实验。我们给请求加了一个 `request_id`，同时打印服务端收到的 `grpc-previous-rpc-attempts`。

```text
Server    request_id=42    attempt=1    previous=-
Server    request_id=42    attempt=2    previous=1
Server    request_id=42    attempt=3    previous=2

Client    收到 1 批数据    Finish() = OK
```

`previous` 表示此前已经尝试过几次。第一次请求中没有这个字段。

现在重置服务端计数器，保持客户端代码和配置不变。服务端的失败分支只增加一行。

```diff
 if (attempt < 3) {
+    writer->SendInitialMetadata();
     return {grpc::StatusCode::UNAVAILABLE, "busy"};
 }
```

重新运行。

```text
Server    request_id=42    attempt=1    previous=-

Client    收到 0 批数据    Finish() = UNAVAILABLE
```

两次实验中，服务端第一次都返回了 `UNAVAILABLE`，也都没有发出任何一条 `Batch`。

**那一行 `SendInitialMetadata()` 改变了什么？**

------

## 二、两种错误响应在网络上有什么区别？

还记得[第三课服务端直接拒绝请求](../day-024-half-close-and-status/README.md#实验二服务端直接拒绝请求)的例子吗？

服务端还没有发送任何响应数据，就已经知道这次调用失败了。此时可以把最终状态直接放在第一个 HTTP/2 HEADERS 帧里。

### 第一次实验，直接返回错误

```text
Client                                      Server
   |                                           |
   |------------- List(42) ------------------->|
   |                                           |
   |<------------ HEADERS ---------------------|
   |              :status = 200                |
   |              grpc-status = 14             |
   |              END_STREAM                   |
   |                                           |
   |              判断是否重试                  |
```

这种响应叫 **Trailers-Only**。`grpc-status = 14` 就是 `UNAVAILABLE`。客户端拿到最终状态时，还没有收到一组独立的初始响应头。

### 第二次实验，先发初始响应头

```text
Client                                      Server
   |                                           |
   |------------- List(42) ------------------->|
   |                                           | SendInitialMetadata()
   |<------------ HEADERS ---------------------|
   |              :status = 200                |
   |                                           |
   |  在这里提交当前尝试                        |
   |                                           |
   |<------------ HEADERS ---------------------|
   |              grpc-status = 14             |
   |              END_STREAM                   |
   |                                           |
   |              返回 UNAVAILABLE             |
```

注意，这两张图里都有 HEADERS。判断是否越过提交边界，要看[这组 HEADERS 表达的含义](https://github.com/grpc/grpc/blob/v1.72.0/doc/PROTOCOL-HTTP2.md#L104-L118)。

为什么收到初始响应头就要停止重试？连第一条业务消息都还没收到啊。

假设服务端在初始元数据里返回了本次查询使用的策略版本 `version=7`，客户端已经读到了它。接下来连接断开，gRPC 悄悄换了一台服务器重新查询，拿到的却是第 8 版的数据。

这样，应用看到的版本号和软件列表就可能来自两次不同的查询。

所以 gRPC 选择了一条统一的边界。**客户端收到独立的初始响应头，就选定这一次尝试，后续即使失败也不再自动重放。**

这就是重试机制中 **Commit** 的含义。此时 RPC 仍然可以继续读写，最终结果也可能是失败。

源码见 [retry_filter_legacy_call_data.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/client_channel/retry_filter_legacy_call_data.cc#L812-L845)。对照第 814 行的 Trailers-Only 分支和第 841 行的 `RetryCommit()`，正好对应上面两张图。

------

## 三、一次 RPC，为什么服务端能执行三次？

回到第一组日志。客户端没有写 `for` 循环，也没有第二次调用 `List()`。

```text
一次 List(42)
    |
    +-- Attempt 1  ----> UNAVAILABLE
    |     退避
    +-- Attempt 2  ----> UNAVAILABLE
    |     退避
    +-- Attempt 3  ----> 收到软件列表，OK
```

每次尝试（Attempt）都有自己的 HTTP/2 Stream。gRPC 在新流上重放之前保存的请求，业务层通过同一个 `reader` 得到最终结果。

这次实验在创建 Channel 时给 `Store.List` 配置了下面的策略。

```cpp
grpc::ChannelArguments args;
args.SetServiceConfigJSON(R"json({
    "methodConfig": [{
        "name": [{"service": "Store", "method": "List"}],
        "retryPolicy": {
            "maxAttempts": 4,
            "initialBackoff": "0.010s",
            "maxBackoff": "0.080s",
            "backoffMultiplier": 2,
            "retryableStatusCodes": ["UNAVAILABLE"]
        }
    }]
})json");

auto channel = grpc::CreateCustomChannel(
    address, grpc::InsecureChannelCredentials(), args);
```

这里有三个容易读错的地方。

- `maxAttempts = 4` 包含第一次请求，按这份策略最多再试 3 次。
- 第一次退避的基准值为 10 ms，之后依次为 20 ms、40 ms。真实 gRPC 会加入[随机抖动](https://github.com/grpc/proposal/blob/master/A6-client-retries.md#exponential-backoff)，避免大量客户端同时重试。
- 这份策略只对 `Store.List` 的 `UNAVAILABLE` 生效。换成 `INVALID_ARGUMENT`，即使服务端直接返回错误，也只会执行一次。

如果像第四课那样给调用设置了 120 ms 的 Deadline，每次重试还能重新获得 120 ms 吗？

假设第一次查询用了 80 ms，实际退避用了 10 ms，第二次查询就只剩下 **30 ms**。所有尝试和退避共用[同一个截止时刻](https://github.com/grpc/proposal/blob/master/A6-client-retries.md#maximum-number-of-retries)。

> 没有配置 `retryPolicy` 时，gRPC 仍可能做[透明重试](https://grpc.io/docs/guides/retry/#retry-configuration)，例如能确定请求尚未交给服务端业务代码时。开头的实验已经进入了 `List()` 函数，靠的是显式配置的重试策略。

------

## 四、写完成以后，gRPC 拿什么重发？

第二课讲过，`OnWriteDone(true)` 回来之后，业务层就可以复用原来的消息对象了。

假设客户端在一条双向流上连续写入了 A、B、C 三条消息，每次写完都复用同一个对象。写完 C，连接断了，服务端还没有返回初始响应头。

如果想在新流上重试，A 和 B 从哪里来？

```text
                      第一次写完    第二次写完    第三次写完
业务层复用同一个对象      [ A ]        [ B ]        [ C ]
gRPC 保留的发送历史       [ A ]        [ A B ]      [ A B C ]
                                                      |
新建 Stream                                    重放 A、B、C
```

[重试过滤器](https://github.com/grpc/grpc/blob/v1.72.0/src/core/client_channel/retry_filter.cc#L52-L74)会保存重放所需的发送数据。即使原来的写完成回调已经执行，仍然可以从第一条消息开始重放。

那一条持续几个小时的双向流，难道要把所有消息都保存下来？

打开[课程实验二](code/retry_scenarios.cpp#L78-L99)。我们把单次 RPC 的重试缓存限制为 64 B，依次提交两个分片。

| 操作 | 重试缓存 | 结果 |
|---|---:|---|
| 提交 40 B | 40 B | 仍能完整重放 |
| 再提交 88 B | 0 B | 合计 128 B，超过上限，提交当前尝试 |
| 收到 `UNAVAILABLE` | 0 B | 直接返回错误，尝试次数为 1 |

为什么日志中的 `peak_buf` 只有 40 B，连 64 B 都没到？

看 [RetryChannel::execute()](code/retry_engine.cpp#L77-L104)，它在放入第二个分片**之前**就检查了总大小。放不下就清空重试缓存，当前尝试仍然会把两个分片都交给后端。

这和第五课的发送缓冲区满了有什么区别？

| 哪个缓冲区满了 | 影响 |
|---|---|
| 第五课的有界发送缓冲区 | 新数据暂时进不来，生产者需要放慢速度 |
| 第六课的重试缓存 | 当前请求可以继续发送，但失去了从头重放的能力 |

这是另一个提交边界。真实 gRPC 还会把[请求初始元数据的大小](https://github.com/grpc/grpc/blob/v1.72.0/src/core/client_channel/retry_filter_legacy_call_data.cc#L1741-L1762)计入预算。

------

## 五、服务端已经很忙了，还要继续重试吗？

假设有 1,000 台 Agent 同时查询软件列表，服务端持续返回 `UNAVAILABLE`。每次调用最多尝试 4 次，最坏就会产生 4,000 次请求。

除了退避，还有两种办法可以减少重试。

### 5.1 服务端告诉客户端等多久

[实验二的后半段](code/retry_scenarios.cpp#L101-L114)中，服务端连续两次返回相同的错误，只修改了一个元数据字段。

```text
第 1 次    grpc-retry-pushback-ms = 45    等 45 ms 再试
第 2 次    grpc-retry-pushback-ms = -1    停止重试
```

第一次用服务端指定的 45 ms 覆盖本地退避。第二次虽然还剩两次机会，客户端也直接结束了调用。

### 5.2 客户端发现最近的失败太多

[实验三](code/retry_scenarios.cpp#L129-L175)让多次 RPC 共用一个令牌计数器。初始值为 10，每次 `UNAVAILABLE` 扣 1，成功加 0.5，扣完以后必须**严格大于 5** 才能重试。这组实验把最大尝试次数改成了 3。

| 调用 | 令牌变化 | 实际尝试次数 | 停止原因 |
|---|---|---:|---|
| RPC 1 | 10 → 9 → 8 → 7 | 3 | 尝试次数用完 |
| RPC 2 | 7 → 6 → 5 | 2 | 恰好到达阈值 |
| RPC 3 | 5 → 4 | 1 | 仍在阈值以下 |

注意第三次调用仍然发出去了。**节流限制的是额外的重试，新的 RPC 仍然有第一次尝试的机会。**

接下来连续成功 5 次，令牌恢复到 6.5。下一个 RPC 第一次尝试失败，扣掉 1，还剩 5.5，终于可以再试一次。

真实源码可以对照 [ShouldRetry()](https://github.com/grpc/grpc/blob/v1.72.0/src/core/client_channel/retry_filter_legacy_call_data.cc#L532-L602) 和 [RecordFailure()](https://github.com/grpc/grpc/blob/v1.72.0/src/core/client_channel/retry_throttle.cc#L82-L106)。课程模拟器对所有失败都扣令牌，真实实现拿到错误状态码后会先判断它是否在可重试列表里。

------

## 六、回到开头，安装任务到底能不能重发？

看一下刚才真实实验中的第一行日志。

```text
Server    request_id=42    attempt=1    previous=-
```

能打印出这行日志，说明请求已经进入了服务端业务代码。此时客户端完全可能还没收到任何响应头。

如果把打印日志换成写数据库呢？假设我们也给创建任务的接口配置了重试，服务端没有做去重。

```text
Agent                                      Server
  |---- CreateInstallTask(request_id=42) --->|  创建任务 1001，事务提交
  |<------------------- X -------------------|  初始响应头到达前断线
  |                                          |
  |     UNAVAILABLE，按策略重试              |
  |---- CreateInstallTask(request_id=42) --->|  又创建了任务 1002
  |<-------------- task_id=1002 -------------|
```

Agent 只拿到一个任务编号，数据库里却有两个任务。**客户端的重试提交点和服务端的数据库提交点，是两个独立的事件。**

我们之前用 `request_id + map` 找到等待响应的回调。现在还需要解决另一个问题，服务端怎样识别两次请求代表同一次安装操作？

一种做法是让 Agent 在用户点击安装时生成一个 `operation_id`，同一次操作跨重试、重连都沿用这个值。

```text
Agent                                      Server
  |---- Create(operation_id=K) ------------->|  创建任务 1001，记录 K
  |<------------------- X -------------------|  响应丢失
  |                                          |
  |---- Create(operation_id=K) ------------->|  已有 K，查到任务 1001
  |<-------------- task_id=1001 -------------|
```

数据库可以对 `(agent_id, operation_id)` 建唯一约束，把去重记录和任务创建放在同一个事务里。并发重发时，命中已有记录的一方校验请求内容，再返回原来的任务编号。

如果原来的 `request_id` 已经满足跨重连稳定、同一业务操作复用、不同操作不冲突，也可以直接用它。关键在于**服务端是否据此保证重复请求只创建一个任务**。

------

## 七、运行课程实验

在 Linux 或 WSL2 下，从仓库根目录执行。

```bash
cd step2/week-04-grpc/day-027-retry-commit-boundary
cmake -S code -B build
cmake --build build --parallel
(cd build && ctest --output-on-failure)
./build/day027_retry_commit_boundary all
```

仓库里的三个场景使用 C++20 在进程内模拟重试决策，无需安装 gRPC。`backoffs=[10,20]ms` 是程序记录的计划退避时间，实验没有实际休眠。

| 场景 | 重点观察 |
|---|---|
| [`header-commit`](code/retry_scenarios.cpp#L20-L75) | 两次结果都有 `INITIAL_HEADERS_RECEIVED`，为什么一次成功、一次失败？ |
| `buffer-and-pushback` | 请求超过缓存上限和服务端要求停止，分别在哪一步结束重试？ |
| `retry-throttle` | 三次 RPC 的尝试次数为什么依次变成 3、2、1？ |

------

## 本节课总结

### 什么时候重试，什么时候停？

看到 `UNAVAILABLE`，先看失败发生在哪一步。下面按课程实验 [RetryChannel::execute()](code/retry_engine.cpp#L70-L176) 的判断顺序，把一次配置了重试策略的 RPC 串起来。

```text
           发起 RPC，缓存请求数据
                    |
      +----------> 发送请求
      |             |
      |         本次成功？ ------------ 是 --> 返回结果
      |             | 否
      |             v
      |     已收到初始响应头？ -------- 是 --> 返回错误
      |             | 否
      |             v
      |       重试缓存已超限？ -------- 是 --> 返回错误
      |             | 否
      |             v
      |       状态码允许重试？ -------- 否 --> 返回错误
      |             | 是
      |             v
      |       服务端禁止重试？ -------- 是 --> 返回错误
      |             | 否
      |             v
      |       尝试次数已用完？ -------- 是 --> 返回错误
      |             | 否
      |             v
      |         触发节流？ ------------ 是 --> 返回错误
      |             | 否
      |             v
      |         退避等待 ------------- 超时 -> DEADLINE_EXCEEDED
      |             | 仍有时间
      |             v
      +------ 新建 Stream，重放请求
```

为什么收到初始响应头和缓存超限都要停？这两个条件在代码里对应同一个判断 `if (result.committed)`。一旦提交，即使还没收到第一条业务响应，也不会再自动重放。仅收到 `Trailers-Only` 错误时，仍可继续检查重试条件。

真实调用的 Deadline 从第一次尝试到最后一次尝试始终有效，发送和退避期间都可能到期。模拟器只记录退避时长，没有启动超时定时器。

### 为什么要做这些限制？

| 机制 | 设计原因 |
|---|---|
| 重试缓存 | 写完成后业务层可以复用消息对象，框架仍需要保留数据才能从头重放 |
| 缓存上限 | 限制长流占用的内存，无法保存完整请求时就放弃重试 |
| 收到初始响应头后提交 | 避免应用读到一次尝试的元数据，又收到另一次尝试的正文 |
| 可重试状态码 | 短暂故障可能恢复，原样重发参数错误的请求通常无济于事 |
| 最大尝试次数 | 限制单次 RPC 给后端增加的请求量，首次发送也占一次 |
| 指数退避与随机抖动 | 给服务端恢复时间，并让大量客户端错开重试时刻 |
| 服务端 Pushback | 允许服务端指定等待时长，或用负值要求停止重试 |
| 重试节流 | 多次 RPC 接连失败时，减少额外尝试，避免进一步加重后端负担 |
| 共享 Deadline | 所有尝试和等待共用调用方给出的时间预算 |

### 框架允许重试，业务就能放心重发吗？

先假设上次请求已经执行成功，再问自己，原样执行第二次会怎样？

查询软件列表可以再查一次。创建安装任务时，要让服务端根据同一个 `operation_id` 找回原来的任务 1001，避免再创建任务 1002。

**gRPC 控制重试的时机、次数和成本，业务层负责保证重复执行的安全性。**

最后回到那条已经收到 80 个响应的双向流。剩下 20 条请求还在等待，连接断开了。

gRPC 能自动在新流上只重发这 20 条吗？[第七课](../day-028-streaming-rpc-lab/README.md)我们沿着一次双向调用的完整生命周期来回答。
