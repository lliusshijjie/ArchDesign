# Day 23 · gRPC 双向流与 Callback Reactor

对应课程：[Day 23 · 双向流与 Callback Reactor](/D:/my_project/ArchDesign/step2/week-04-grpc/day-023-bidi-reactor/README.md)

上一节我们研究了一个 C++ 对象如何经过 Protobuf 序列化、gRPC 消息封装、HTTP/2 分帧，最终传输到对端。

今天我们往上走一层，研究**异步通信框架如何管理读写操作和对象生命周期**。

考虑到你已经接触过 Muduo、线程池以及 SP6 驱动与 EMC 的异步通信，今天我们重点研究以下几个工程问题。

- 双向流如何实现真正的异步读写？
- 为什么允许同时读写，却不允许同时发起两次写？
- 异步操作过程中，消息对象究竟由谁管理？
- 回调尚未执行完成时，连接断开怎么办？
- 为什么 gRPC 源码中可以出现 `delete this`？
- 外部业务线程还持有 Reactor 指针时，如何安全销毁对象？

这节课涉及的设计思想，也可以直接迁移到你们自己的 C++ 异步通信框架中。

------

# 一、理解双向流 Bidirectional Streaming

我们沿用上一节讨论过的终端管理系统。

假设有一个终端 Agent 和一个管理中心。

Agent 需要主动上报：

- 心跳信息
- 终端状态
- 安全告警
- 任务执行结果

管理中心需要主动下发：

- 新的安全策略
- 扫描任务
- 软件安装任务

定义如下接口。

```
service AgentService {
    rpc Session(stream AgentMessage)
        returns (stream ServerMessage);
}

message AgentMessage {
    uint64 request_id = 1;
    string content = 2;
}

message ServerMessage {
    uint64 request_id = 1;
    string content = 2;
}
```

双方建立一次 RPC 后，就可以持续通信。

```
Agent                              Server
  │                                   │
  │ ──────── 终端注册 ────────────────► │
  │ ◄─────── 注册成功 ───────────────── │
  │                                   │
  │ ──────── 心跳上报 ────────────────► │
  │ ──────── 进程告警 ────────────────► │
  │                                   │
  │ ◄─────── 策略更新 ───────────────── │
  │ ◄─────── 扫描任务 ───────────────── │
  │                                   │
  │ ──────── 扫描进度 ────────────────► │
  │ ──────── 扫描结果 ────────────────► │
  │                                   │
```

这里所有消息可以属于同一个 HTTP/2 Stream。

双方各自决定什么时候发送消息，读写方向相互独立。同一方向内的消息保持发送顺序。

## 1.1 如果让你自己实现

使用传统同步阻塞 API，最容易想到的方式是创建两个线程。

```
// 接收线程
void ReadThread()
{
    ServerMessage msg;

    while (stream->Read(&msg)) {
        HandleMessage(msg);
    }
}
// 发送线程
void WriteThread()
{
    while (running) {
        auto msg = queue.pop();

        if (!stream->Write(msg)) {
            break;
        }
    }
}
```

这种实现没有问题。

但是如果服务端要维护大量终端会话，每条会话都占用独立的阻塞线程，线程资源和调度开销就会成为需要考虑的问题。

于是我们引入异步模型。

------

# 二、Callback Reactor 编程模型

gRPC C++ 提供了三种主要的编程方式。

| API                 | 编程模型     | 特点                               |
| ------------------- | ------------ | ---------------------------------- |
| Sync API            | 同步阻塞     | 简单直观                           |
| CompletionQueue API | 异步完成队列 | 手动处理事件、Tag 和状态机         |
| Callback API        | 异步回调     | 框架负责完成事件派发，业务实现回调 |

本节重点学习 Callback API，这也是目前 gRPC 官方推荐优先使用的 C++ API。[官方最佳实践](https://grpc.io/docs/languages/cpp/best_practices/)

其中有两个非常重要的类。

```
grpc::ClientBidiReactor<Request, Response>
grpc::ServerBidiReactor<Request, Response>
```

每次双向流 RPC 通常对应一个客户端 Reactor 对象和一个服务端 Reactor 对象。

## 2.1 与 Muduo 的 Reactor 有什么关系？

还记得之前学习 Muduo 时写过的代码吗？

```
server.setConnectionCallback(...);
server.setMessageCallback(...);
server.setWriteCompleteCallback(...);
```

gRPC 采用了类似的事件驱动思想。

| Muduo                   | gRPC Callback           |
| ----------------------- | ----------------------- |
| `TcpConnection`         | 一次 RPC 对应的 Reactor |
| `send()`                | `StartWrite()`          |
| `MessageCallback`       | `OnReadDone()`          |
| `WriteCompleteCallback` | `OnWriteDone()`         |
| 连接关闭后的清理        | `OnDone()`              |

不过两者的事件语义有区别。

Muduo 更多关注 Socket 的读写就绪以及连接缓冲区，而 gRPC Callback API 向应用暴露的是**异步操作的完成事件**。

可以将其理解为更接近 Proactor 的编程体验。

```
                 应用层 Reactor
                 ┌──────────────┐
                 │ StartRead    │
                 │ StartWrite   │
                 └──────┬───────┘
                        │ 提交操作
                        ▼
                 gRPC Runtime
                 ┌──────────────┐
                 │ 序列化        │
                 │ HTTP/2       │
                 │ 网络 I/O     │
                 │ 完成事件调度   │
                 └──────┬───────┘
                        │ 操作完成
                        ▼
                 ┌──────────────┐
                 │ OnReadDone   │
                 │ OnWriteDone  │
                 │ OnDone       │
                 └──────────────┘
```

------

# 三、异步读写到底是如何工作的？

先看客户端的核心 API。

```
class ClientBidiReactor {
public:
    void StartCall();

    void StartRead(Response* msg);

    void StartWrite(const Request* msg);

    void StartWritesDone();

    void AddHold();
    void RemoveHold();

    virtual void OnReadDone(bool ok);

    virtual void OnWriteDone(bool ok);

    virtual void OnWritesDoneDone(bool ok);

    virtual void OnDone(const grpc::Status& status);
};
```

这里省略了部分重载和内部实现。

真实源码：[client_callback.h 第 213 行](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/client_callback.h#L213)

可以先将这些接口分为两类。

| 主动发起操作        | 异步完成回调         |
| ------------------- | -------------------- |
| `StartRead()`       | `OnReadDone()`       |
| `StartWrite()`      | `OnWriteDone()`      |
| `StartWritesDone()` | `OnWritesDoneDone()` |
| 整个 RPC 生命周期   | `OnDone()`           |

## 3.1 异步读取

假设我们有一个客户端 Reactor。

```
class AgentReactor
    : public grpc::ClientBidiReactor<
          AgentMessage, ServerMessage> {
private:
    ServerMessage in_msg_;
};
```

启动一次读取。

```
StartRead(&in_msg_);
```

调用返回时，消息可能还没有到达。

gRPC 记住了你提供的接收缓冲区，等收到消息并完成反序列化之后，再调用：

```
void OnReadDone(bool ok) override
{
    if (ok) {
        HandleMessage(in_msg_);

        StartRead(&in_msg_);
    }
}
```

注意最后这一句。

```
StartRead(&in_msg_);
```

**每次 `StartRead()` 只申请读取一条消息。**

如果还想继续接收，就需要重新发起一次读取。

整个过程如下。

```
StartRead(&in_msg_)
        │
        │ 等待网络数据，调用线程可以返回
        ▼
收到消息 A
        │
        ▼
OnReadDone(true)
        │
        ├── 处理消息 A
        │
        └── StartRead(&in_msg_)
                    │
                    ▼
                收到消息 B
                    │
                    ▼
              OnReadDone(true)
                    │
                    └── StartRead(...)
```

这实际上构成了一条由完成回调驱动的异步循环。

如果收到：

```
OnReadDone(false);
```

说明本次读取没有得到有效消息，应该停止继续读取。具体原因可能是对端结束发送，也可能是取消、超时或网络异常，客户端最终需要结合 `OnDone(status)` 判断整个 RPC 的结果。

------

## 3.2 异步写入

写入也是类似的。

```
StartWrite(&out_msg_);
```

gRPC 完成这次写操作后：

```
void OnWriteDone(bool ok) override
{
    if (ok) {
        // 可以继续发送下一条消息
    }
}
```

这里有一个重要区别需要记住。

**`OnWriteDone(true)` 表示当前写操作成功完成，消息缓冲区可以复用。它不能证明对端已经处理完这条消息。**

例如，你向服务端发送了一个软件扫描请求。

```
Agent                                 Server
  │                                      │
  │ ──────── 扫描结果上报 ───────────────► │
  │                                      │
  │ OnWriteDone(true)                    │
  │                                      │ 开始业务处理
  │                                      │ 写入数据库
  │                                      │
  │ ◄──────── 业务确认 ACK ────────────── │
```

如果你需要确认对端业务已经执行成功，仍然需要设计业务层 ACK。

这也正好对应上一节你提到的 `request_id + map` 机制。

------

# 四、双向流最重要的并发约束

gRPC C++ Callback API 有一条必须遵守的规则。

> **每条 RPC 流的每一端，同时最多允许一个在途读操作和一个在途写操作。**

在途操作（In-flight Operation）指已经提交，但尚未收到对应完成回调的操作。

## 4.1 哪些操作是允许的？

```
StartRead(&read_msg);
StartWrite(&write_msg);
```

✅ 合法。

```
StartRead(&read_msg1);
StartRead(&read_msg2);
```

❌ 非法，前一次读取还没完成。

```
StartWrite(&write_msg1);
StartWrite(&write_msg2);
```

❌ 非法，前一次写入还没完成。

```
StartWrite(&write_msg1);

void OnWriteDone(bool ok)
{
    if (ok) {
        StartWrite(&write_msg2);
    }
}
```

✅ 合法，可以在完成回调内部直接启动下一次写入。

```
时间 ───────────────────────────────────────────►

读方向   [──── Read 1 ────][── Read 2 ──][── Read 3 ──]

写方向   [─ Write 1 ─][──── Write 2 ───][─ Write 3 ──]

         ◄────── 读写可以同时进行 ──────►
```

## 4.2 结合实际实验理解

今天的配套实验中，客户端发送三条请求，服务端每收到一条请求就回复两条消息。

我已经运行了实验，下面是本次运行的客户端事件顺序，可以逐步观察读写操作和消息对象的使用状态。

​    

注意实验事件 `#11`。客户端已经开始发送第三条请求，此时第一次读取仍然没有完成。这就是全双工异步通信。

## 4.3 为什么同一方向只允许一个在途操作？

我们直接看 gRPC v1.72.0 的真实源码。

在 [client_callback.h 第 620 行](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/client_callback.h#L620)，客户端流内部定义了以下成员。

```
grpc::internal::CallOpSet<
    grpc::internal::CallOpSendInitialMetadata,
    grpc::internal::CallOpSendMessage,
    grpc::internal::CallOpClientSendClose>
    write_ops_;

grpc::internal::CallbackWithSuccessTag write_tag_;
```

以及：

```
grpc::internal::CallOpSet<
    grpc::internal::CallOpRecvMessage<Response>>
    read_ops_;

grpc::internal::CallbackWithSuccessTag read_tag_;
```

你可以看到，每条流内部有独立的：

- `write_ops_`
- `write_tag_`
- `read_ops_`
- `read_tag_`

读和写分别复用自己的操作对象。

再看写入实现。

```
void Write(const Request* msg,
           grpc::WriteOptions options) override
{
    // 省略部分逻辑

    write_ops_.SendMessagePtr(msg, options);

    callbacks_outstanding_.fetch_add(
        1, std::memory_order_relaxed);

    call_.PerformOps(&write_ops_);
}
```

源码：[client_callback.h 第 482 行](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/client_callback.h#L482)

如果前一次 `write_ops_` 还处于使用状态，应用又提交第二次写，就会破坏这个操作对象的状态。

这里也体现了 gRPC 的一个设计选择：

**框架维护有限的在途操作，应用层负责待发送消息的排队。**

------

# 五、应用层如何实现多线程异步发送？

这是本节课第一个非常有实际工程价值的部分。

假设你们的 Agent 有三个业务线程。

```
心跳线程 ──────────┐
                  │
告警线程 ──────────┼────► gRPC 双向流
                  │
任务执行线程 ──────┘
```

三个线程随时可能调用：

```
reactor->Send(msg);
```

显然不能在 `Send()` 内部直接无条件调用 `StartWrite()`。

我们需要一个发送队列。

## 5.1 核心成员变量

```
class AgentReactor
    : public grpc::ClientBidiReactor<
          AgentMessage, ServerMessage> {
private:
    std::mutex mutex_;

    std::deque<AgentMessage> send_queue_;

    bool writing_ = false;
    bool stopping_ = false;

    ServerMessage read_msg_;
};
```

## 5.2 业务线程提交消息

下面先看发送队列部分的示意实现。外部线程对 Reactor 的生命周期保护，稍后通过 Hold 补齐。

```
bool Send(AgentMessage msg)
{
    std::lock_guard lock(mutex_);

    if (stopping_) {
        return false;
    }

    send_queue_.push_back(std::move(msg));

    TryStartWriteLocked();

    return true;
}
```

## 5.3 尝试启动写操作

```
void TryStartWriteLocked()
{
    if (writing_ || stopping_ || send_queue_.empty()) {
        return;
    }

    writing_ = true;

    StartWrite(&send_queue_.front());
}
```

## 5.4 写完成后继续发送

```
void OnWriteDone(bool ok) override
{
    std::lock_guard lock(mutex_);

    writing_ = false;

    send_queue_.pop_front();

    if (!ok) {
        stopping_ = true;
        return;
    }

    TryStartWriteLocked();
}
```

假设三个线程连续提交 A、B、C 三条消息，整个队列的变化如下。

```
初始状态

Queue = [ ]
writing = false


提交 A

Queue = [ A ]
          ↑
      StartWrite
writing = true


提交 B、C

Queue = [ A | B | C ]
          ↑
        写入中


OnWriteDone(A)

Queue = [ B | C ]
          ↑
      StartWrite


OnWriteDone(B)

Queue = [ C ]
          ↑
      StartWrite


OnWriteDone(C)

Queue = [ ]
writing = false
```

对应课程源码：

- [OnWriteDone() (line 130)](/D:/my_project/ArchDesign/step2/week-04-grpc/day-023-bidi-reactor/code/test_reactors.cpp#L130)
- [maybeStartNextWriteLocked() (line 153)](/D:/my_project/ArchDesign/step2/week-04-grpc/day-023-bidi-reactor/code/test_reactors.cpp#L153)

实际生产环境还应该增加队列长度或总字节数限制，否则发送速度长期低于生产速度，内存就会持续增长。这个问题会在 Day 26 流量控制中进一步讨论。

------

# 六、消息对象的生命周期管理

这是今天最重要的 C++ 知识点。

注意 `StartWrite` 的参数。

```
void StartWrite(const Request* msg);
```

为什么传递的是一个指针？

这个指针指向的对象由谁释放？

## 6.1 gRPC 对消息对象的约定

gRPC 官方源码明确规定，调用方保留消息对象的所有权，并保证在 `OnWriteDone()` 被调用之前，消息不能被修改或删除。

可以理解为一次临时借用。

```
应用持有消息对象
       │
       │ StartWrite(&msg)
       ▼
gRPC 正在使用消息
       │
       │ 禁止修改
       │ 禁止析构
       │ 禁止移动导致地址失效
       │
       ▼
OnWriteDone(ok)
       │
       ▼
应用可以重新使用或释放消息
```

注意，C++ 对象的所有权始终在应用层。

[官方 StartWrite 契约](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/client_callback.h#L226)

## 6.2 常见错误一：使用栈上的局部变量

```
void Send()
{
    AgentMessage msg;

    msg.set_content("hello");

    StartWrite(&msg);
}
```

这段代码有什么问题？

```
线程 A                         gRPC 工作线程

创建 msg
    │
StartWrite(&msg)
    │
函数返回
    │
msg 析构
    │
    │                         继续使用 msg
    │                              ↑
    │                          悬空指针
```

这是典型的异步对象生命周期错误。

消息对象必须至少存活到写完成回调开始执行。

## 6.3 常见错误二：直接修改正在发送的对象

即使将消息对象改成成员变量，也不一定安全。

```
class AgentReactor {
    AgentMessage msg_;

    void Send()
    {
        msg_.set_content("hello");

        StartWrite(&msg_);

        msg_.set_content("world");  // 错误
    }
};
```

这里对象虽然还活着，但应用已经在 gRPC 允许复用之前修改了它。

生命周期管理其实包含两个问题：

1. 对象是否仍然存活。
2. 当前是否允许访问和修改对象。

`shared_ptr` 能帮助解决第一个问题，第二个问题仍然需要额外的同步和状态管理。

## 6.4 常见错误三：vector 扩容

这也是为什么前面我使用了 `std::deque`。

假设使用下面的实现。

```
std::vector<AgentMessage> queue_;

queue_.push_back(msg1);

StartWrite(&queue_[0]);

queue_.push_back(msg2);
queue_.push_back(msg3);
```

如果此时 `vector` 发生扩容：

```
扩容前

0x1000
┌──────────┐
│   msg1   │ ◄── gRPC 持有的地址
└──────────┘


扩容后

0x2000
┌──────────┬──────────┬──────────┐
│   msg1   │   msg2   │   msg3   │
└──────────┴──────────┴──────────┘

0x1000 已释放
   ↑
gRPC 仍然持有旧地址
```

即使你的所有 `push_back` 都加了互斥锁，这个问题依然存在。

因为异步运行时不会使用你业务代码中的互斥锁保护该指针。

可以选择以下设计：

| 容器                          | 是否适合此场景                           |
| ----------------------------- | ---------------------------------------- |
| `vector<Message>`             | 扩容可能导致地址失效                     |
| `deque<Message>`              | 两端插入时已有元素引用保持有效           |
| `list<Message>`               | 节点地址稳定                             |
| `vector<unique_ptr<Message>>` | 扩容移动智能指针，堆上的消息地址保持稳定 |
| 独立的 `current_write_` 成员  | 将正在发送的对象与待发送队列分离         |

我个人比较推荐最后一种设计，尤其适用于业务逻辑复杂的长连接系统。

```
std::deque<AgentMessage> pending_;

std::optional<AgentMessage> current_write_;
```

启动发送：

```
current_write_.emplace(
    std::move(pending_.front())
);

pending_.pop_front();

StartWrite(&current_write_.value());
```

发送完成：

```
void OnWriteDone(bool ok) override
{
    std::lock_guard lock(mutex_);

    current_write_.reset();

    // 根据 ok 和关闭状态决定是否发送下一条
}
```

这样 `current_write_` 本身就可以表示当前是否有写操作在途，待发送队列也可以在取消时单独清理。

## 6.5 读取缓冲区也存在相同的问题

观察下面这段代码。

```
void OnReadDone(bool ok) override
{
    if (!ok) {
        return;
    }

    thread_pool_.submit([this]() {
        HandleMessage(read_msg_);
    });

    StartRead(&read_msg_);
}
```

这个问题在实际业务开发中非常容易出现。

业务线程池可能还没有开始处理上一条消息，gRPC 就已经开始向 `read_msg_` 写入下一条消息了。

正确思路是让异步任务持有独立的消息对象。

```
void OnReadDone(bool ok) override
{
    if (!ok) {
        return;
    }

    auto msg = std::move(read_msg_);

    thread_pool_.submit(
        [msg = std::move(msg)]() mutable {
            HandleMessage(msg);
        }
    );

    StartRead(&read_msg_);
}
```

这里假设 `HandleMessage` 是独立函数，线程池任务不再依赖 Reactor 的 `this` 指针。

如果任务仍然需要访问 Reactor，就涉及下一个更复杂的问题。

------

# 七、Reactor 对象自身的生命周期管理

前面讨论了消息什么时候可以释放。

现在我们讨论整个 Reactor 什么时候可以释放。

假设服务端创建了一个 Reactor。

```
grpc::ServerBidiReactor<
    AgentMessage, ServerMessage>*
Session(grpc::CallbackServerContext* context)
{
    return new SessionReactor(context);
}
```

这个对象会被 gRPC Runtime 持有指针，并用于派发异步回调。

```
                   SessionReactor
                 ┌─────────────────┐
                 │ read_msg_       │
                 │ write_queue_    │
                 │ mutex_          │
                 │ session_state_  │
                 └────────┬────────┘
                          │
        ┌─────────────────┼──────────────────┐
        ▼                 ▼                  ▼
   OnReadDone       OnWriteDone          OnCancel
    线程 A             线程 B              线程 C
```

这里有一个非常重要的事实。

**gRPC 允许同一个 Reactor 的多个普通回调并发执行。**

例如：

```
OnReadDone(true);
OnWriteDone(true);
OnCancel();
```

可能由不同线程同时执行。

所以不能假设一个 Reactor 永远绑定在某个特定线程上。

这一点与 Muduo 中常见的 One Loop Per Thread 模型有明显区别。

这也是前面发送队列需要互斥锁保护的原因。

------

## 7.1 调用 Finish 后可以立即释放对象吗？

看下面的服务端代码。

```
void OnReadDone(bool ok) override
{
    if (!ok) {
        Finish(grpc::Status::OK);

        delete this;
    }
}
```

这是错误的。

因为调用 `Finish()` 只是发起结束 RPC 的操作。

此时可能还有：

- 其他正在执行的普通回调。
- 已经提交但尚未完成的读取。
- 尚未返回的取消回调。
- 运行时内部的完成操作。

如果此时释放 Reactor，就可能发生 Use After Free。

## 7.2 正确的释放时机：OnDone

```
void OnDone() override
{
    delete this;
}
```

这也是 gRPC 官方示例中经常出现的写法。

`OnDone()` 具备几个重要保证：

- 每次 RPC 最终只调用一次。
- 调用前其他 Reactor 回调已经执行完成。
- 不会与同一 Reactor 的其他 gRPC 回调并发。
- gRPC 在调用它之后不会再访问该 Reactor。

因此，对于由 `new` 创建、采用自销毁模式且没有外部悬空引用的服务端 Reactor，可以在这里执行 `delete this`。

当然，如果对象由外部 RAII 容器管理，就应当在这里通知所有者完成释放，不能再自行 `delete this`。

课程中的实现：[FanoutEchoServerReactor::OnDone() (line 81)](/D:/my_project/ArchDesign/step2/week-04-grpc/day-023-bidi-reactor/code/test_reactors.cpp#L81)

------

# 八、深入源码：gRPC 如何保证 OnDone 的安全性？

这一部分是我认为今天最值得学习的架构设计。

我们看真实的 gRPC C++ 源码。

在 [client_callback.h 第 641 行](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/client_callback.h#L640)，存在这样一个成员变量。

```
std::atomic<intptr_t> callbacks_outstanding_{3};
```

它是一个原子计数器。

初始值为 3，对应预先登记的启动操作、`StartCall` 和最终状态操作。

之后每次提交异步读写操作，都会增加计数。

```
callbacks_outstanding_.fetch_add(
    1,
    std::memory_order_relaxed
);
```

### 8.1 写完成后如何处理？

观察 [client_callback.h 第 560 行](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/client_callback.h#L560)。

```
reactor_->OnWriteDone(ok);

MaybeFinish(/*from_reaction=*/true);
```

读取完成也是类似的。

```
reactor_->OnReadDone(ok);

MaybeFinish(/*from_reaction=*/true);
```

注意这两行代码的**执行顺序**。

先执行用户回调，等用户回调返回后，再尝试减少计数。

为什么？

假设反过来写。

```
MaybeFinish();

reactor_->OnWriteDone(ok);
```

如果此次减计数刚好使计数器归零：

```
线程 A                         线程 B

计数器减为0
    │
    ├────────────────────────► OnDone()
    │                             │
    │                          delete this
    │
OnWriteDone()
    │
访问已经析构的对象
```

这种时序就会产生严重的生命周期错误。

所以，**一个异步操作的生命周期不仅要覆盖 I/O 完成，还必须覆盖对应的用户回调执行过程。**

### 8.2 MaybeFinish 的内部实现

真实源码经过简化后：

```
void MaybeFinish(bool from_reaction)
{
    if (callbacks_outstanding_.fetch_sub(
            1,
            std::memory_order_acq_rel) == 1) {

        grpc::Status status =
            std::move(finish_status_);

        auto* reactor = reactor_;

        // 清理内部调用资源

        reactor->OnDone(status);
    }
}
```

完整源码：[MaybeFinish 第 589 行](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/client_callback.h#L589)

实际实现还会根据是否处于回调线程，决定直接执行 `OnDone` 或将其提交给执行器。

这里：

```
fetch_sub(1) == 1
```

表示当前线程是最后一个释放计数的线程。

举一个简化示例，假设只剩三个待完成事项。

```
初始 outstanding = 3

线程 A：读完成
        OnReadDone()
        outstanding 3 → 2

线程 B：收到最终状态
        outstanding 2 → 1

线程 C：写完成
        OnWriteDone()
        outstanding 1 → 0
                    │
                    ▼
                 OnDone()
                    │
                    ▼
                  析构
```

即使三个线程同时执行 `fetch_sub()`，也只有一个线程能够观察到旧值为 1。

这就是利用原子计数实现唯一终结回调的经典设计。

你应该也能联想到 `shared_ptr` 控制块中的引用计数机制。

------

# 九、AddHold 与 RemoveHold 解决什么问题？

上面的计数器可以跟踪 gRPC 已知的异步操作。

但是如果还有一个外部业务线程呢？

例如：

```
auto* reactor = new AgentReactor();

reactor->StartCall();

thread_pool.submit([reactor]() {
    auto result = ScanAllFiles();

    reactor->Send(result);
});
```

假设扫描需要 10 秒，但是服务端在第 1 秒就结束了 RPC。

```
时间        gRPC 线程                 业务线程

0s         StartCall                 开始扫描

1s         收到结束状态
           OnDone()
           delete this

2s                                   正在扫描

...

10s                                  扫描完成
                                     reactor->Send()
                                           ↑
                                       悬空指针
```

gRPC 并不知道还有一个外部任务持有 Reactor 指针。

这时候客户端就需要使用 Hold 机制。

## 9.1 AddHold

正确的顺序是先将 Reactor 绑定到 Stub，再增加 Hold，最后启动调用。

```
stub->async()->Session(&context_, this);

AddHold();

StartRead(&read_msg_);

StartCall();
```

`AddHold()` 必须在 `StartCall()` 之前完成。

它向 gRPC 声明，外部执行路径将来还可能在这个 Reactor 上发起操作。

## 9.2 RemoveHold

当外部生产线程已经结束，并确定以后不会再访问 Reactor 时：

```
reactor->RemoveHold();

// 此后不要再访问 reactor
```

这一次调用可能使整个 RPC 满足最终清理条件。

真实源码非常简单。

```
void AddHold(int holds) override
{
    callbacks_outstanding_.fetch_add(
        holds,
        std::memory_order_relaxed);
}

void RemoveHold() override
{
    MaybeFinish(/*from_reaction=*/false);
}
```

源码：[client_callback.h 第 530 行](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/client_callback.h#L530)

你会发现，Hold 直接复用了前面讲过的原子计数器。

这是一个很巧妙的设计。

```
             callbacks_outstanding_
                        │
        ┌───────────────┼────────────────┐
        ▼               ▼                ▼
    异步读写操作      RPC 启动与结束       外部 Hold
        │               │                │
        └───────────────┼────────────────┘
                        │
                   全部释放
                        ▼
                     OnDone
```

### 9.3 今天的实验结果

课程中专门设计了一个服务端提前结束的场景。

客户端调用 `AddHold()`，服务端快速返回 `PERMISSION_DENIED`，外部线程在约 60ms 后才释放 Hold。

本次实际运行结果：

```
[at 35ms]
server_finished=1
holds=1
client_on_done=0
```

虽然服务端已经结束，但是客户端的 `OnDone()` 尚未执行。

释放之后：

```
[after RemoveHold]
client_on_done=1
status=PERMISSION_DENIED
```

源码：[bidi_scenarios.cpp 第 81 行 (line 81)](/D:/my_project/ArchDesign/step2/week-04-grpc/day-023-bidi-reactor/code/bidi_scenarios.cpp#L81)

这里需要注意三个问题：

- Hold 仅用于客户端 Reactor。
- Hold 不会阻止 RPC 网络层结束，也不能保证后续发送成功。
- 每个 Hold 都必须释放，包括异常、取消和提前返回路径。

如果外部线程一直等待 `OnDone()` 通知自己退出，同时 `OnDone()` 又在等待这个线程调用 `RemoveHold()`，就会形成循环等待。

------

# 十、取消与销毁过程中最容易出现的竞态

现在考虑一个更复杂的场景。

服务端正在发送一条消息：

```
StartWrite(&response_);
```

与此同时，客户端调用：

```
context.TryCancel();
```

服务端可能收到：

```
OnCancel();
```

那么能否在这里直接结束？

```
void OnCancel() override
{
    Finish(grpc::Status::CANCELLED);
}
```

这里有一个容易忽略的前提。

**服务端的 `Finish()` 也属于写方向的终结操作，存在尚未完成的普通写操作时，不能直接调用 `Finish()`。**

官方的 [C++ Callback FAQ 第 24 条](https://grpc.io/docs/languages/cpp/best_practices/) 明确说明了这一限制。

同时，服务端即使收到 `OnCancel()`，仍然需要最终调用一次 `Finish()`。

## 10.1 我在课程实验中发现的一个问题

当前课程代码 [test_reactors.cpp 第 94 行 (line 94)](/D:/my_project/ArchDesign/step2/week-04-grpc/day-023-bidi-reactor/code/test_reactors.cpp#L94) 的逻辑是：

```
if (!finish_called_ &&
    (cancelled_ ||
     (read_closed_ &&
      !write_in_flight_ &&
      write_queue_.empty()))) {

    finish_called_ = true;

    Finish(...);
}
```

你可以看出，只要 `cancelled_ == true`，就可以绕过 `write_in_flight_` 的判断。

我额外构造了一个测试，在服务端写操作尚未完成时触发客户端取消。

实际输出：

```
#8   server StartWrite
#12  client TryCancel
#14  server OnCancel
#15  server Finish
#17  server OnWriteDone(false)
#18  server OnDone
#19  server ReactorDestroyed
```

课程模拟运行时允许这种顺序，但真实 gRPC 的 API 契约要求避免这种情况。

## 10.2 更合理的结束判断

在本实验的状态模型下，可以将结束条件调整为：

```
void MaybeFinishLocked()
{
    if (finish_called_) {
        return;
    }

    if (write_in_flight_) {
        return;
    }

    if (cancelled_) {
        finish_called_ = true;

        Finish(grpc::Status::CANCELLED);
        return;
    }

    if (read_closed_ && write_queue_.empty()) {
        finish_called_ = true;

        Finish(grpc::Status::OK);
    }
}
```

然后由三个回调共同推动结束状态。

```
OnReadDone(false)
    └── MaybeFinishLocked()

OnWriteDone(ok)
    └── MaybeFinishLocked()

OnCancel()
    └── MaybeFinishLocked()
```

我在临时副本中修改判断条件后，再次运行了相同场景。

```
#8   server StartWrite
#12  client TryCancel
#14  server OnCancel
#15  server OnWriteDone(false)
#16  server Finish
#17  server OnDone
#18  server ReactorDestroyed
```

这样正在发送的消息就可以先安全结束，再执行 RPC 的终结操作。

对于完整生产实现，还需要处理独立的写失败路径，并保证外部业务任务已经停止发起新操作。

------

# 十一、将今天的内容迁移到实际项目

假设让你自己设计一个类似 gRPC 的异步通信框架。

现在应该可以抽象出以下核心结构。

```
class AsyncSession {
private:
    // 读写状态保护
    std::mutex mutex_;

    // 接收缓冲
    Message read_buffer_;

    // 等待发送的消息
    std::deque<Message> pending_;

    // 正在发送的消息
    std::optional<Message> current_write_;

    // 生命周期计数
    std::atomic<int> outstanding_;

    // 关闭状态
    bool read_closed_ = false;
    bool cancelled_ = false;
    bool finish_called_ = false;
};
```

这里实际上管理了三种不同的生命周期。

| 生命周期       | 开始               | 结束          |
| -------------- | ------------------ | ------------- |
| 单条读取消息   | `StartRead`        | `OnReadDone`  |
| 单条发送消息   | `StartWrite`       | `OnWriteDone` |
| 整个 RPC 对象  | 创建并绑定 Reactor | `OnDone`      |
| 客户端外部操作 | `AddHold`          | `RemoveHold`  |

再结合上一节学习的请求 ID 映射机制，一个完整的异步 RPC 会话可以同时具备：

```
AsyncSession
    │
    ├── RequestMap           请求与业务响应关联
    ├── ReadBuffer           接收消息
    ├── WriteQueue           发送排队
    ├── CurrentWrite         在途消息
    ├── CallbackExecutor     回调调度
    ├── OutstandingCounter   生命周期管理
    └── SessionState         取消与关闭管理
```

这些模块解决的是不同维度的问题。

------

# 十二、本节课总结

今天最需要掌握的是六条规则。

1. **每条流可以同时存在一个在途读和一个在途写。**
2. **同一方向的连续操作通过完成回调串联。**
3. **消息缓冲区必须存活到对应的完成回调，期间不能违规修改。**
4. **普通回调之间允许并发，需要保护共享状态。**
5. **客户端外部异步操作通过 Hold 纳入生命周期管理。**
6. **`OnDone` 是整个 Reactor 最终清理的安全时机。**

本次我在 WSL 中运行了课程原有的三组实验，全部通过。额外的取消竞态实验也已验证。实验使用课程自建的 C++20 模拟运行时，真实 gRPC 行为通过 v1.72.0 上游源码及官方契约核对。发现的取消时序问题仅在临时副本中进行了验证，没有修改仓库代码。

------

## 最后留给你一个更深入的 C++ 设计问题

假设你来设计这个异步框架，你可能会想到：

```
class Session :
    public std::enable_shared_from_this<Session>
{
public:
    void StartAsyncTask()
    {
        auto self = shared_from_this();

        thread_pool.submit([self]() {
            self->DoSomething();
        });
    }
};
```

这样每个异步任务都持有一个 `shared_ptr`，只要还有任务没有执行完，对象就不会析构。

那么问题来了。

**既然 `shared_ptr` 已经能够管理异步对象的生命周期，为什么 gRPC 还要自己实现 `callbacks_outstanding_`、`AddHold()`、`RemoveHold()` 和 `OnDone()` 这一整套机制？**

这里涉及一个比引用计数更深层的架构问题——**对象的内存生命周期与业务操作的生命周期，究竟有什么区别？**
