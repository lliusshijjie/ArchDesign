# gRPC 第三课 · 半关闭与最终状态

对应实验 [Day 24 · Half-Close and Status](code/)

前两节课我们分别学习了：

- **第一课**，Protobuf 序列化与 gRPC 消息成帧。
- **第二课**，双向流的异步读写、Reactor 和对象生命周期管理。

今天我们解决一个非常重要的问题。

**双向异步通信建立起来之后，双方如何优雅地结束通信，并且确认整个 RPC 是否成功？**

------

# 一、从一个实际的业务场景开始

假设我们设计了一个求和服务。

```
service Calculator {
    rpc Compute(stream Request) returns (stream Response);
}
```

客户端连续发送数字，服务端负责统计数量、计算总和，最终返回结果。

```
Client                         Server
  |                               |
  |----------- 10 --------------->|
  |----------- 20 --------------->|
  |----------- 30 --------------->|
  |                               |
  |                               | sum = 60
  |                               |
  |                               | 还会不会有 40？
  |                               |
```

现在出现了一个问题。

服务端怎么知道客户端已经发送完毕？

如果客户端等待服务端返回计算结果，而服务端还在等待客户端发送下一个数字，双方就会一直等待，直到超时或取消。

当然，你可以自己设计一条特殊的业务消息。

```
struct Request {
    int value;
    bool is_last;
};
```

但 gRPC 本身已经提供了这种通信能力。

```
StartWritesDone();
```

这就是今天的第一个核心概念。

**Half-Close，半关闭。**

------

# 二、什么是半关闭？

还记得我们学习 Muduo 时讲过的 TCP 半关闭吗？

```
shutdown(sockfd, SHUT_WR);
```

执行之后，本端停止发送数据，但仍然可以接收对端的数据。

gRPC 的半关闭与这个概念非常相似。

```
StartWritesDone();
```

区别在于它作用于当前 RPC 对应的 HTTP/2 Stream，底层 TCP 连接仍然能够承载其他 RPC。

## 2.1 正常的双向通信

```
Client                         Server
  |                               |
  |============ Write ===========>|
  |                               |
  |<=========== Write ============|
  |                               |

  可读、可写                     可读、可写
```

## 2.2 客户端执行半关闭

```
Client                         Server
  |                               |
  |------ StartWritesDone() ----->|
  |                               |
  X                               |
  |                               |
  |<=========== Write ============|
  |                               |

  可读、禁止写                   可写、上行结束
```

服务端仍然可以继续返回任意数量的响应。

## 2.3 服务端结束整个 RPC

```
Client                         Server
  |                               |
  |<---------- Response ----------|
  |<---------- Response ----------|
  |<---------- Response ----------|
  |                               |
  |<---------- Finish(OK) --------|
  |                               |
OnDone(OK)                     OnDone()
  |                               |
  X                               X
```

至此，整个 RPC 生命周期结束。图中省略了双方各自等待未完成操作的过程。

------

# 三、完整的异步通信生命周期

结合上一节课的 Callback Reactor，我们把整个过程串起来。

```
       ClientReactor                    ServerReactor
             |                                |
         StartCall()                          |
         StartRead()                      StartRead()
             |                                |
       StartWrite(10) ------------------> OnReadDone(true)
       OnWriteDone(true)                      |
             |                            StartRead()
             |                                |
       StartWrite(20) ------------------> OnReadDone(true)
       OnWriteDone(true)                      |
             |                            StartRead()
             |                                |
       StartWrite(30) ------------------> OnReadDone(true)
       OnWriteDone(true)                      |
             |                            StartRead()
             |                                |
       StartWritesDone() ---------------> OnReadDone(false)
       OnWritesDoneDone(true)                 |
             |                            计算结果
             |                                |
       OnReadDone(true) <--------------- StartWrite(count=3)
         StartRead()                      OnWriteDone(true)
             |                                |
       OnReadDone(true) <--------------- StartWrite(sum=60)
         StartRead()                      OnWriteDone(true)
             |                                |
       OnReadDone(true) <--------------- StartWrite(done)
         StartRead()                      OnWriteDone(true)
             |                                |
             | <------------------------- Finish(OK)
             |                                |
       OnReadDone(false)                      |
             |                                |
         OnDone(OK)                        OnDone()
             |                                |
         释放资源                          释放资源
```

这是本节课最重要的一张图，展示了一种正常执行顺序。实际运行时，读写回调可能并发执行，两端回调之间也没有严格的全局先后顺序。

注意其中三个完全不同的事件。

| 事件                | 含义                                |
| ------------------- | ----------------------------------- |
| `StartWritesDone()` | 客户端声明自己不会再发送消息        |
| `OnReadDone(false)` | 当前读取方向结束，没有下一条消息    |
| `OnDone(status)`    | 整个 RPC 已经完成，可以检查最终状态 |

**写结束、读结束、RPC 结束，是三个不同的概念。**

------

# 四、结合上一节课的代码理解

其实上一节课的实验代码已经使用了半关闭。

打开 [test_reactors.cpp · 第 160 行](../day-023-bidi-reactor/code/test_reactors.cpp#L160)。

## 4.1 客户端什么时候停止写入？

```
void QueuedBidiClientReactor::maybeStartNextWriteLocked()
{
    if (write_in_flight_ || writes_done_sent_) {
        return;
    }

    if (!write_queue_.empty()) {
        write_in_flight_ = true;
        StartWrite(&write_queue_.front());
    } else {
        writes_done_sent_ = true;
        StartWritesDone();
    }
}
```

假设发送队列中存在三条消息。

```
write_queue_

+----+----+----+
| 10 | 20 | 30 |
+----+----+----+
```

整个执行过程如下。

```
StartWrite(10)
    |
OnWriteDone(true)
    |
pop_front()
    |
StartWrite(20)
    |
OnWriteDone(true)
    |
pop_front()
    |
StartWrite(30)
    |
OnWriteDone(true)
    |
pop_front()
    |
队列为空
    |
StartWritesDone()
```

这里有两个关键变量。

```
bool write_in_flight_;
bool writes_done_sent_;
```

- `write_in_flight_` 保证同一时间只有一个写操作正在执行。
- `writes_done_sent_` 保证半关闭只执行一次。

### 一个实际工程中容易出现的问题

假设我们的客户端支持多个业务线程随时提交请求。

```
业务线程 A ----+
              |
业务线程 B ----+----> WriteQueue ----> gRPC
              |
业务线程 C ----+
```

此时能不能在发送队列为空的时候，立即调用 `StartWritesDone()`？

**不能。**

队列暂时为空，后续仍然可能出现新的业务请求。

上一节课能够这么写，是因为构造 Reactor 时就已经放入了所有请求。

实际工程中通常需要增加一个状态。

```
bool input_closed_ = false;
```

只有同时满足以下条件，才能正常执行半关闭。

```
if (input_closed_ &&
    write_queue_.empty() &&
    !write_in_flight_ &&
    !writes_done_sent_) {

    writes_done_sent_ = true;
    StartWritesDone();
}
```

其中 `input_closed_` 由业务层明确设置，表示所有生产者都已经停止提交请求。

这些状态检查和更新需要在同一同步机制保护下完成。

这也是为什么通信框架通常需要区分两个接口。

```
SendMessage(message);

CloseWrite();
```

------

# 五、服务端收到半关闭之后怎么办？

服务端会通过读完成回调感知到上行数据结束。

```
void OnReadDone(bool ok) override
{
    if (!ok) {
        read_closed_ = true;
        maybeFinishLocked();
        return;
    }

    ProcessRequest(request_);

    StartRead(&request_);
}
```

这里是简化的示意代码，省略了加锁和取消处理。

在正常半关闭的情况下，`OnReadDone(false)` 表示客户端已经发送完所有消息。

但要注意，取消和通信异常同样可能导致 `ok == false`。

现在思考一个问题。

假设服务端已经收到了全部请求，但是仍有大量响应没有发送完毕。

```
Client                         Server
  |                               |
  |------ StartWritesDone() ----->|
  |                               |
  |                       +----------------+
  |                       | response_1     |
  |                       | response_2     |
  |                       | response_3     |
  |                       +----------------+
  |                               |
```

此时服务端能不能直接调用 `Finish()`？

如果希望正常发送完这些响应，就必须先等待发送队列排空，并等待已经发起的写操作完成。

这就回到了我们上一节课修复过的生命周期问题。

打开 [test_reactors.cpp · 第 97 行](../day-023-bidi-reactor/code/test_reactors.cpp#L97)。

```
void FanoutEchoServerReactor::maybeFinishLocked()
{
    if (finish_called_ || write_in_flight_) {
        return;
    }

    if (cancelled_ ||
        (read_closed_ && write_queue_.empty())) {

        finish_called_ = true;

        Finish(cancelled_
            ? Status{StatusCode::kCancelled, "cancelled"}
            : Status{StatusCode::kOk, ""});
    }
}
```

现在再看这段代码，应该就更容易理解了。

```
                maybeFinishLocked()
                        |
                是否已经 Finish？
                  /           \
                是             否
                |              |
              return     是否正在写？
                          /       \
                        是         否
                        |          |
                      return    是否取消？
                                /      \
                              是        否
                              |         |
                       Finish(CANCELLED) |
                                        |
                              是否读结束且队列为空？
                                  /          \
                                是            否
                                |             |
                            Finish(OK)      return
```

这里还有一个值得拓展的工程问题。

如果服务端将请求投递到线程池执行，那么还需要考虑正在处理的业务任务。

```
if (read_closed_ &&
    pending_jobs_ == 0 &&
    write_queue_.empty() &&
    !write_in_flight_ &&
    !finish_called_) {

    finish_called_ = true;
    Finish(grpc::Status::OK);
}
```

否则，可能出现业务线程刚刚计算完结果，准备向发送队列添加响应，RPC 却已经结束的情况。

------

# 六、半关闭在 HTTP/2 底层是如何实现的？

回忆第一节课，我们讲过 gRPC 的协议分层。

```
+---------------------------+
|       业务消息对象          |
+---------------------------+
|        Protobuf           |
+---------------------------+
|     gRPC Message Framing  |
+---------------------------+
|          HTTP/2           |
+---------------------------+
|           TCP             |
+---------------------------+
```

半关闭最终依赖 HTTP/2 提供的一个标志位。

```
END_STREAM
```

当一个方向发送了带有 `END_STREAM` 标志的帧，就表示这个方向的数据已经发送完毕。

## 6.1 实际的协议交互

这是本节课第一个 C++ 实验模拟的帧序列。

```
Client                                  Server
  |                                        |
  |--- HEADERS --------------------------->|
  |    :path = /orders.Batch/Compute       |
  |                                        |
  |--- DATA (10) ------------------------->|
  |--- DATA (20) ------------------------->|
  |--- DATA (30) ------------------------->|
  |                                        |
  |--- DATA (END_STREAM) ----------------->|
  |                                        |
  |          客户端半关闭                   |
  |                                        |
  |<-- HEADERS ----------------------------|
  |    :status = 200                       |
  |                                        |
  |<-- DATA (count=3) ---------------------|
  |<-- DATA (sum=60) ----------------------|
  |<-- DATA (done) ------------------------|
  |                                        |
  |<-- HEADERS (END_STREAM) ---------------|
  |    grpc-status = 0                     |
  |    x-checksum = 60                     |
  |                                        |
```

注意两个 `END_STREAM`。

| 方向            | 含义                               |
| --------------- | ---------------------------------- |
| Client → Server | 客户端请求发送完毕                 |
| Server → Client | 服务端响应发送完毕，并提供最终状态 |

实际 gRPC 实现也可以将客户端的 `END_STREAM` 附加到最后一个 DATA 帧上。

## 6.2 HTTP/2 Stream 状态变化

```
        Client                         Server

         IDLE                           IDLE
           |                              |
           +--------- HEADERS ----------->|
           |                              |
         OPEN                           OPEN
           |                              |
           +------- END_STREAM ---------->|
           |                              |
   HALF_CLOSED_LOCAL             HALF_CLOSED_REMOTE
           |                              |
           |<---------- DATA -------------+
           |<---------- DATA -------------+
           |                              |
           |<------ END_STREAM -----------+
           |                              |
         CLOSED                         CLOSED
```

整个过程中，底层 TCP 连接可以始终处于连接状态。

对应本节课的模拟实现 [half_close_stream.cpp · 第 93 行](code/half_close_stream.cpp#L93)。

```
bool HalfCloseChannel::clientWritesDone()
{
    if (client_state_ != StreamState::kOpen ||
        client_writes_done_) {
        return false;
    }

    client_writes_done_ = true;

    client_state_ = StreamState::kHalfClosedLocal;
    server_state_ = StreamState::kHalfClosedRemote;

    appendWire(
        WireFrameKind::kClientDataEndStream,
        true,
        "StartWritesDone()"
    );

    return true;
}
```

服务端的写入逻辑依然允许 `kHalfClosedRemote` 状态。

```
if (server_finished_ ||
    (server_state_ != StreamState::kOpen &&
     server_state_ != StreamState::kHalfClosedRemote)) {
    return false;
}
```

这就是半关闭能够继续接收响应的原因。

协议原文可以阅读 [HTTP/2 RFC 9113 §5.1 Stream States](https://www.rfc-editor.org/rfc/rfc9113.html#section-5.1)。

------

# 七、为什么 HTTP 200 并不代表 gRPC 调用成功？

这是今天的第二个核心知识点。

在普通 HTTP 服务中，我们经常使用 HTTP 状态码判断请求是否成功。

```
HTTP/1.1 200 OK
```

但是 gRPC 还拥有自己的状态码体系。

假设服务端开始返回响应。

```
HEADERS
    :status = 200
    content-type = application/grpc

DATA
    response_1

DATA
    response_2

DATA
    response_3
```

发送完第三条响应之后，数据库突然发生异常。

此时 HTTP 200 已经发送出去了，服务端无法回头修改之前的响应头。

应该如何通知客户端这次 RPC 最终失败了？

gRPC 使用 **Trailers，尾部元数据**。

```
HEADERS
    :status = 200

DATA
    response_1

DATA
    response_2

DATA
    response_3

TRAILERS
    grpc-status = 13
    grpc-message = database error
    END_STREAM
```

这样就能够在整个流式传输结束时提供准确的最终状态。

常见的 gRPC 状态码如下。

| 状态码 | 枚举                | 含义           |
| ------ | ------------------- | -------------- |
| 0      | OK                  | 成功           |
| 1      | CANCELLED           | 调用被取消     |
| 3      | INVALID_ARGUMENT    | 参数错误       |
| 4      | DEADLINE_EXCEEDED   | 超过截止时间   |
| 5      | NOT_FOUND           | 资源不存在     |
| 7      | PERMISSION_DENIED   | 没有操作权限   |
| 8      | RESOURCE_EXHAUSTED  | 资源耗尽       |
| 9      | FAILED_PRECONDITION | 前置条件不满足 |
| 13     | INTERNAL            | 内部错误       |
| 14     | UNAVAILABLE         | 服务不可用     |
| 16     | UNAUTHENTICATED     | 身份认证失败   |

因此，客户端最终应该检查：

```
void OnDone(const grpc::Status& status) override
{
    if (status.ok()) {
        std::cout << "RPC succeeded\n";
    } else {
        std::cout << "RPC failed: "
                  << status.error_code()
                  << " "
                  << status.error_message()
                  << '\n';
    }
}
```

协议细节可以参考 [gRPC over HTTP/2 官方协议文档](https://github.com/grpc/grpc/blob/v1.72.0/doc/PROTOCOL-HTTP2.md)。

------

# 八、实验验证

我运行了本节课全部三个 C++ 模拟实验，测试均通过。

同时使用真实的 `grpcio 1.72.0` 在本机建立了客户端和服务端，进行了额外的对照实验。

## 实验一：客户端半关闭后继续接收响应

[实验源码 · 第 29 行](code/half_close_scenarios.cpp#L29)

客户端执行：

```
ch.clientWrite("10");
ch.clientWrite("20");
ch.clientWrite("30");

ch.clientWritesDone();
```

服务端读取全部请求后执行：

```
ch.serverWrite("count=3");
ch.serverWrite("sum=60");
ch.serverWrite("done");

ch.serverFinish(
    GrpcStatus{GrpcStatusCode::kOk, ""},
    {{"x-checksum", "60"}}
);
```

真实 gRPC 对照实验的运行结果：

```
before half-close:
    server has 3 inputs
    first read still pending: True

server got request EOF after [10, 20, 30]

after half-close:
    client got ['count=3', 'sum=60', 'done']
    call done? False

final status:
    OK
    x-checksum = 60
```

这里有一个非常值得注意的现象。

客户端已经收到了全部三条业务响应，甚至收到了名为 `done` 的消息，此时 RPC 仍然没有结束。

实验中特意让服务端等待客户端读完三条消息，再发送最终状态，以便观察这个时间窗口。

## 实验二：服务端直接拒绝请求

[实验源码 · 第 82 行](code/half_close_scenarios.cpp#L82)

假设客户端没有携带身份认证信息。

```
Client                           Server
  |                                 |
  |---------- HEADERS ------------->|
  |---------- DATA ---------------->|
  |                                 |
  |                            鉴权失败
  |                                 |
  |<--------- HEADERS --------------|
  |           :status = 200         |
  |           grpc-status = 16      |
  |           END_STREAM            |
  |                                 |
OnDone(UNAUTHENTICATED)             |
```

服务端可以直接返回最终状态，整个过程没有任何业务响应消息。

这种协议形式称为 **Trailers-Only**。

真实调用也得到了相同的最终状态。

```
UNAUTHENTICATED
missing token
```

所以客户端必须能够处理一次响应消息都没有收到的情况。

## 实验三：服务端提前结束 RPC

[实验源码 · 第 120 行](code/half_close_scenarios.cpp#L120)

```
Client                             Server
  |                                   |
  |---------- item-1 ---------------->|
  |                                   |
  |<--------- partial-ack ------------|
  |                                   |
  |                             发现业务错误
  |                                   |
  |<--------- Finish(FAILED) ---------|
  |                                   |
  |---------- item-2 --------X        |
  |                                   |
OnDone(FAILED_PRECONDITION)           |
```

服务端拥有提前结束 RPC 的能力，无须等待客户端主动半关闭。

这里还需要注意模拟器与真实 gRPC 的差别。模拟器固定了消息排空和写入失败的顺序。真实异步环境中，客户端可能尚未感知服务端关闭，错误状态也可能导致部分待接收消息无法交付。

具体可以参考 [gRPC C++ Callback 官方最佳实践](https://grpc.io/docs/languages/cpp/best_practices/#callback-streaming-api)。

### 额外的真实对照实验

为了验证收到业务响应能否代表 RPC 成功，我让服务端在两次调用中发送完全相同的业务消息，最后分别返回成功和失败。

实际结果如下。

| 客户端观察到的事件 | 第一次调用 | 第二次调用          |
| ------------------ | ---------- | ------------------- |
| 收到 count=3       | ✓          | ✓                   |
| 收到 sum=60        | ✓          | ✓                   |
| 收到 done          | ✓          | ✓                   |
| 此时 RPC 已结束    | 否         | 否                  |
| 最终状态           | OK         | FAILED_PRECONDITION |

**即使接收到完全相同的业务数据，两次 RPC 的最终结果也可能不同。**

这正是 `OnDone(status)` 存在的意义。

------

# 九、深入真实 gRPC C++ 源码

现在我们从框架实现的角度，看一下调用 `StartWritesDone()` 之后究竟发生了什么。

以下基于 gRPC v1.72.0。

## 9.1 应用层 Reactor

[client_callback.h · 第259行](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/client_callback.h#L259)

```
void StartWritesDone() {
    stream_->WritesDone();
}
```

继续向下追踪。

## 9.2 构造底层操作

[client_callback.h · 第505行](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/client_callback.h#L505)

核心逻辑可以简化为：

```
writes_done_ops_.ClientSendClose();

call_.PerformOps(&writes_done_ops_);
```

可以发现，半关闭同样是一个异步操作。

## 9.3 转换为 gRPC Core 操作

[call_op_set.h · 第576行](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/impl/call_op_set.h#L576)

对应的底层操作类型为：

```
GRPC_OP_SEND_CLOSE_FROM_CLIENT
```

最终交给 HTTP/2 Transport 层。

## 9.4 HTTP/2 Transport 层

[writing.cc · 第380行](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/writing.cc#L380)

传输层负责生成带有 `END_STREAM` 标志的 HTTP/2 帧。

整个调用链可以总结为：

```
业务层
    |
StartWritesDone()
    |
stream_->WritesDone()
    |
ClientSendClose()
    |
GRPC_OP_SEND_CLOSE_FROM_CLIENT
    |
gRPC Core
    |
HTTP/2 Transport
    |
DATA + END_STREAM
    |
网络传输
```

半关闭操作完成后，客户端得到：

```
OnWritesDoneDone(bool ok)
```

这个回调只表示半关闭操作的完成情况，无法证明服务端已经完成业务处理。

而最终状态有一条独立的接收路径。

```
finish_ops_.ClientRecvStatus(
    context_,
    &finish_status_
);
```

对应 [client_callback.h · 第580行](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/client_callback.h#L580)。

从源码层面也可以看到，发送关闭信号与接收最终状态是两个独立操作。

------

# 十、站在框架设计者的角度重新理解生命周期

如果让我们自己设计一个类似 gRPC 的异步通信框架，可以把一次 RPC 的生命周期拆分成三个维度。

```
+-------------------------------------------+
|                 RPC Call                  |
|                                           |
|   Write State                             |
|   OPEN ------> WRITING ------> CLOSED     |
|                                           |
|   Read State                              |
|   OPEN ------> READING ------> CLOSED     |
|                                           |
|   Call State                              |
|   ACTIVE ----> FINISHING ----> DONE       |
|                                           |
+-------------------------------------------+
```

读写可以同时进行，各自独立推进，整个 RPC 则需要管理所有未完成的异步操作。

对应到 C++ 对象可能具有以下成员。

```
class RpcCall {
private:
    // 写方向
    std::deque<Message> write_queue_;
    bool write_in_flight_ = false;
    bool writes_done_sent_ = false;

    // 读方向
    Message read_buffer_;
    bool read_closed_ = false;

    // 整体生命周期
    bool finish_called_ = false;
    bool cancelled_ = false;

    // 尚未完成的业务任务
    size_t pending_jobs_ = 0;

    // 最终结果
    Status final_status_;

    std::mutex mutex_;
};
```

这是一个抽象设计示例，实际客户端与服务端的状态字段会有所区别。

你现在应该能够理解，为什么第二节课我们反复强调不能在 `OnReadDone(false)` 中直接释放 Reactor 对象。

因为此时：

- 可能还有正在进行的写操作。
- 可能还有尚未执行的异步回调。
- 可能还有尚未完成的业务任务。
- 可能还没有收到最终 RPC 状态。

在 Callback API 中，`OnDone()` 是 gRPC 对 Reactor 发出的最后一次回调。应用还需要确保自己持有的外部任务和引用已经得到妥善处理。

------

# 十一、本节课总结

记住下面这张表，前三节课的内容基本就串起来了。

| 接口                 | 解决的问题                         |
| -------------------- | ---------------------------------- |
| `StartCall()`        | 开始一次 RPC                       |
| `StartRead()`        | 异步接收下一条消息                 |
| `OnReadDone(true)`   | 成功接收到一条消息                 |
| `OnReadDone(false)`  | 读取方向结束                       |
| `StartWrite()`       | 异步发送一条消息                   |
| `OnWriteDone()`      | 本次写操作完成，可以处理发送缓冲区 |
| `StartWritesDone()`  | 客户端主动关闭写方向               |
| `OnWritesDoneDone()` | 客户端半关闭操作完成               |
| `Finish(status)`     | 服务端声明最终 RPC 状态            |
| `OnDone()`           | RPC 生命周期结束                   |

最后，我给你留一道贴近实际工程的思考题。

假设我们把你们 SP6 软件商店中基于 `req_id` 的异步通信机制移植到一条 gRPC 双向长流上。

```
std::unordered_map<
    uint64_t,
    std::function<void(Response)>
> pending_requests;
```

当前已经发送了 100 条请求，成功收到了 80 条响应，剩余 20 条请求仍然保存在 `pending_requests` 中。

此时突然触发：

```
OnReadDone(false);

OnDone(grpc::StatusCode::UNAVAILABLE);
```

**这剩余的 20 个回调函数应该如何处理？能否直接重连并重新发送这 20 条请求？**

这个问题会贯穿接下来的[第四课 Deadline 与取消传播](../day-025-deadline-cancellation/README.md)，以及第六课 RPC 重试与请求提交边界。
