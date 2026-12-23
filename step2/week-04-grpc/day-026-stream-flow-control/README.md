# gRPC 第五课 · HTTP/2 流量控制

对应实验 [Day 26 · HTTP/2 Flow Control](code/)

还记得第二课的发送队列吗？

服务端对队首消息调用 `StartWrite()`。等 `OnWriteDone()` 回来，才把这条消息移出队列，再发送下一条。

假设现在服务端正在向终端 Agent 推送软件列表。客户端处理得比较慢，暂时没有调用下一次 `StartRead()`。

**服务端还能继续发送吗？**

我们先做一个实验。

------

## 一、只多发了一个字节，为什么多等了 200 ms？

定义一个简单的服务端流式接口。

```proto
syntax = "proto3";

service Store {
    rpc List(Request) returns (stream Batch);
}

message Request {
    uint32 bytes = 1;
}

message Batch {
    bytes contents = 1;
}
```

为了方便观察，我们让服务端只发送一批数据。客户端已经发起 RPC，故意等约 200 ms 才调用第一次 `StartRead()`。

第一次，`contents` 填入 65,526 字节。

```text
时间          Server                         Client
  0 ms        StartWrite()
  0 ms        OnWriteDone(true)

200 ms                                       StartRead()
201 ms                                       OnReadDone(true)
```

客户端还没有调用 `StartRead()`，服务端的写操作就已经完成了。

第二次，其他条件保持不变，只把 `contents` 增加 **1 字节**。

```text
时间          Server                         Client
  0 ms        StartWrite()
                 |
                 |  等待约 200 ms
                 |
200 ms                                       StartRead()
201 ms        OnWriteDone(true)
204 ms                                       OnReadDone(true)
```

注意，两次 `StartWrite()` 都很快返回了。第二次迟迟没有到来的是**写完成回调**。

为什么偏偏是 65,526 和 65,527 这两个数字？

------

## 二、先算一算，网络上到底发送了多少数据

回忆第一课，`contents` 还需要经过 Protobuf 序列化，再加上 gRPC 的 5 字节消息头。

以第一批响应数据为例。

```text
          gRPC                  Protobuf
    +--------------+-------+----------+--------------------+
    |   消息头     |  Tag  | 长度字段 |      contents      |
    +--------------+-------+----------+--------------------+
           5 B        1 B      3 B            65,526 B
```

字段编号为 1，`bytes` 类型对应的 Tag 是 `0x0A`。这两次的内容长度都需要 3 字节的 Varint 表示。

| 数据长度 | 第一次 | 第二次 |
|---|---:|---:|
| `contents` | 65,526 B | 65,527 B |
| Protobuf 序列化后 | 65,530 B | 65,531 B |
| 加上 gRPC 消息头 | **65,535 B** | **65,536 B** |

两次响应的差别，恰好落在一个边界上。

**HTTP/2 的流窗口和连接窗口初始值都是 65,535 字节。**

你可以把窗口理解成发送端维护的一个整数，表示接收端当前还允许它发送多少字节。

实验中，每个 HTTP/2 DATA 帧最多携带 16,384 字节。下面是第二次调用实际发出的前四帧。

| DATA 帧 | 本帧载荷 | 发送后剩余窗口 |
|---|---:|---:|
| 第 1 帧 | 16,384 B | 49,151 B |
| 第 2 帧 | 16,384 B | 32,767 B |
| 第 3 帧 | 16,384 B | 16,383 B |
| 第 4 帧 | **16,383 B** | **0 B** |

为什么第 4 帧少发了一个字节？

因为此时窗口只剩 16,383 B，即使还有数据，发送端也不能再多发了。

第一次实验到这里刚好发完。第二次实验还剩 **1 B**。

还有一个第一课留下的细节。四个 HTTP/2 帧一共有 36 字节的帧头，为什么没有扣除？

[HTTP/2 流量控制](https://www.rfc-editor.org/rfc/rfc9113.html#section-6.9.1)按 DATA 帧的载荷长度计数。gRPC 的 5 字节消息头在载荷里面，HTTP/2 自己的 9 字节帧头在载荷外面。

> 实验使用 gRPC C++ 1.51.1 Callback API。为了固定窗口，两端都关闭了带宽时延积（BDP）探测，消息未压缩。抓帧确认本次初始流窗口为 65,535 B。实际 gRPC 连接可以[动态调整窗口](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/flow_control.cc#L247-L274)。

------

## 三、最后一个字节是怎么发出去的？

假设现在由你设计接收端。缓冲区有了可用空间，你会怎样通知发送端？

HTTP/2 专门定义了一种控制帧。

```text
WINDOW_UPDATE
```

它携带一个增量。例如当前窗口剩余 32 B，收到增量为 64 B 的更新，新的窗口就是 96 B。

再看第二次实验抓到的帧，特别留意第一条 `WINDOW_UPDATE` 的 ID。

```text
Server                                           Client
   |                                                |
   |------------ DATA  16,384 B ------------------->|
   |------------ DATA  16,384 B ------------------->|
   |------------ DATA  16,384 B ------------------->|
   |------------ DATA  16,383 B ------------------->|
   |                                                |
   |<----------- WINDOW_UPDATE (ID=0, +49,152) -----|
   |                                                |
   |            最后 1 B 仍然没有发出                |
   |                                                | StartRead()
   |<----------- WINDOW_UPDATE (ID=1, +65,536) -----|
   |<----------- WINDOW_UPDATE (ID=0, +16,384) -----|
   |                                                |
   |------------ DATA       1 B ------------------->|
   |                                                | OnReadDone(true)
```

上图只列出响应方向的 DATA 和相关窗口更新。

**客户端明明已经增加了 49,152 字节的窗口，为什么连 1 字节都发不出去？**

### 3.1 一次发送要同时检查两个窗口

HTTP/2 允许多个 RPC 复用一条 TCP 连接，因此需要分别限制单条流和整条连接。

```text
               Connection Window
              同一方向的所有流共享
                       |
           +-----------+-----------+
           |                       |
     Stream 1 Window         Stream 3 Window
        软件列表                 策略查询
```

每发送 1 字节 DATA 载荷，都要同时扣除 1 字节的流窗口和 1 字节的连接窗口。

收到 `WINDOW_UPDATE` 时，再根据帧头里的 Stream ID 决定增加哪个窗口。

- `ID = 0`，增加整条连接的窗口。
- `ID = 1`，只增加 Stream 1 的窗口。

现在回到刚才的抓帧记录。第一条更新只补充了连接窗口。

```text
待发送数据             1 B
连接窗口          49,152 B
Stream 1 窗口          0 B

允许发送 = min(1, 49152, 0) = 0 B
```

等客户端发起读取，Stream 1 的窗口也得到了更新，剩下的 1 字节才得以发出。

注意 `+65,536` 这个增量。它表示这条流接下来允许多发多少字节，并不要求和当前消息还缺的 1 字节相等。

### 3.2 为什么收到完整消息之前，就可以更新窗口？

如果必须等 `OnReadDone(true)` 执行之后才能更新窗口，就会出现下面的情况。

```text
服务端等窗口更新，才能发送最后 1 B
                 ↑               |
                 |               ↓
客户端等最后 1 B，才能交付完整消息
```

所以 gRPC 在组装消息的过程中，就可以根据当前的读取需求和缓冲情况增加接收额度。**一条消息完全可以大于初始窗口，分多次传完。**

可以看一下 [flow_control.cc · DesiredAnnounceSize](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/flow_control.cc#L317-L357) 中的 `min_progress_size_`。

`StartRead()` 和 `WINDOW_UPDATE` 没有固定的一一对应关系。第一组实验也说明了，`OnWriteDone(true)` 表示本次写操作完成，无法据此判断对端业务代码是否已经处理了消息。参见 [gRPC 流量控制指南](https://grpc.io/docs/guides/flow-control/)。

------

## 四、一条流读得慢，会不会影响其他 RPC？

假设 Agent 在同一条连接上同时发起两次 RPC。

```text
Stream 1    下载软件列表，客户端暂时不读
Stream 3    查询安装策略，客户端正常读取
```

如果只依靠 TCP 的接收窗口，TCP 能区分哪些字节属于软件列表，哪些属于策略查询吗？

TCP 看到的是一条有序字节流。HTTP/2 能通过 Stream ID 区分这两个调用，也就可以分别控制它们的发送进度。

打开 [课程实验二](code/flow_scenarios.cpp#L104-L179)。为方便计算，实验把流窗口缩小到 128 B。

### 情况一，连接窗口为 512 B

Stream 1 先发送 128 B，随后客户端一直不读。

```text
               Connection Window
                 512 - 128 = 384 B
                         |
             +-----------+-----------+
             |                       |
       Stream 1 = 0 B          Stream 3 = 128 B
           暂停                    可以发送
```

实验中，Stream 3 每次发送 64 B，客户端读完后及时更新窗口。最终它顺利传输了 256 B，期间 Stream 1 一直处于暂停状态。

### 情况二，连接窗口也只有 128 B

同样让 Stream 1 先发出 128 B。

```text
               Connection Window
                 128 - 128 = 0 B
                        |
            +-----------+-----------+
            |                       |
      Stream 1 = 0 B          Stream 3 = 128 B
          暂停                     暂停
```

这时，Stream 3 连第一批 64 B 都发不出去。

随后客户端从 Stream 1 读取 64 B，模拟器分别更新两个窗口。此时 Stream 1 已经没有待发数据，Stream 3 终于发出了自己的 64 B。

**流窗口耗尽，限制的是这一条流。连接窗口耗尽，同一连接上所有流在这个方向的非空 DATA 都要等。**

窗口限制具有方向性。服务端发不出响应数据时，客户端仍可以往反方向发送请求，`WINDOW_UPDATE` 等控制帧也不消耗 DATA 窗口。

------

## 五、结合源码看发送过程

### 5.1 一帧最多能发多少字节？

打开 [flow_control.cpp · pumpTransmit()](code/flow_control.cpp#L46-L90)。

整个发送过程最关键的代码只有几行。

```cpp
const int64_t quota = std::min<int64_t>({
    static_cast<int64_t>(s.send_buf.size()),
    static_cast<int64_t>(cfg_.max_frame_size),
    s.send_window,
    conn_send_window_
});
```

假设当前有 100 B 等待发送，单帧最多携带 64 B，流窗口剩余 48 B，连接窗口剩余 32 B。

这一帧能发多少？

```text
min(100, 64, 48, 32) = 32 B
```

发完后，同时更新两个窗口。

```cpp
s.send_window     -= quota;  // 48 -> 16
conn_send_window_ -= quota;  // 32 -> 0
```

下一轮即使流窗口还有 16 B，也要等待连接窗口更新。

### 5.2 写入 192 B，为什么只发出了 128 B？

打开 [FlowControlConfig](code/flow_control.hpp#L12-L20)。我们用模拟器的六个默认参数，把一次发送和恢复的过程画出来。

先看发送端。Stream 1 和 Stream 3 共用一个连接窗口，各自有独立的流窗口和发送缓冲区。

```text
                         Connection Window
                    initial_conn_window = 512 B
                                 |
                +----------------+----------------+
                |                                 |
            Stream 1                          Stream 3
  initial_stream_window = 128 B     initial_stream_window = 128 B
                |                                 |
           Send Buffer                       Send Buffer
  max_send_buffer_bytes = 192 B     max_send_buffer_bytes = 192 B
```

现在只向 Stream 1 写入 192 B。我们把这段数据标记为 A、B、C 三段，每段 64 B。[enqueueWrite()](code/flow_control.cpp#L31-L44) 把数据放进缓冲区，此时两个窗口都还没有扣减。

```text
    Stream 1 发送缓冲区                 Client
+--------+--------+--------+               |
| A 64 B | B 64 B | C 64 B |               |
+--------+--------+--------+               |
             |                             |
             |  max_frame_size = 64 B      |
             |                             |
             |------ DATA A (64 B) ------->|
             |------ DATA B (64 B) ------->|
             |                             |
             |  C 留在发送缓冲区           |
```

调用一次 `pumpTransmit()` 可以连续发出多帧。发完 A、B 后，再算一次 C 的发送额度。

```text
                    Connection Window
                    512 - 128 = 384 B
                            |
              +-------------+-------------+
              |                           |
          Stream 1                    Stream 3
       128 - 128 = 0 B                  128 B
              |                           |
        [ C 还剩 64 B ]              [ 缓冲区为空 ]
           暂停发送                  有数据就能发

     待发字节    单帧上限    流窗口    连接窗口
min(   64,          64,        0,        384   ) = 0 B
```

**192 B 是每条流的缓冲区上限，128 B 是初始流窗口，64 B 是单帧载荷上限。** 发送 A、B 时，连接窗口减少了 128 B，Stream 3 自己的窗口一直没变。

### 5.3 客户端读了两次，为什么第二次才恢复发送？

看 [consumeRecv()](code/flow_control.cpp#L92-L121)。客户端从 Stream 1 连续读取两次，每次 32 B。模拟器会把读到的字节数分别记在流和连接上。

```text
                   consumeRecv(1, 32) × 2
                              |
               +--------------+--------------+
               |                             |
       Stream 1 累计消费              整条连接累计消费
   stream_announce_threshold      conn_announce_threshold
             64 B                          64 B
               |                             |
第一次    32 B < 64 B                   32 B < 64 B
           暂不更新                      暂不更新
               |                             |
第二次  32 + 32 = 64 B                32 + 32 = 64 B
               |                             |
   WINDOW_UPDATE(ID=1, +64)      WINDOW_UPDATE(ID=0, +64)
               |                             |
       流窗口 0 -> 64 B             连接窗口 384 -> 448 B
```

两个计数器分别清零。此时再调用 `pumpTransmit()`，发送额度变为 `min(64, 64, 64, 448) = 64 B`，正好可以发完 C。

```text
                         发送 C 之前       发送 C 之后
Stream 1 发送缓冲区          64 B  ------->    0 B
Stream 1 窗口                64 B  ------->    0 B
Connection 窗口             448 B  ------->  384 B
Stream 3 窗口               128 B  ------->  128 B
```

两个阈值都是 64 B，为什么需要两个计数器？

换个场景。假设两条流都有数据可读，计数器都从 0 开始，这次客户端从两条流**各读 32 B**。

```text
       Stream 1 读了 32 B          Stream 3 读了 32 B
          流窗口不更新                流窗口不更新
                |                          |
                +------------+-------------+
                             |
                    连接累计 32 + 32 = 64 B
                             |
                  WINDOW_UPDATE(ID=0, +64)
```

**流计数器只统计本流，连接计数器统计同一方向上所有流的消费量。** 这一次只有连接窗口得到更新，两条流各自的 32 B 仍然保留在自己的计数器里。

### 5.4 对照真实 gRPC 源码

真实 gRPC C++ 源码沿用课程的 `v1.72.0` 版本，建议按下面的顺序阅读。

| 源码 | 重点关注 |
|---|---|
| [writing.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/writing.cc#L359-L385) | `max_outgoing()` 和 `FlushBytes()` 如何计算本次可发送的字节数 |
| [flow_control.h](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/flow_control.h#L367-L378) | `SentData()` 如何同时扣减两级窗口 |
| [frame_window_update.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/frame_window_update.cc#L94-L129) | 收到窗口更新后，如何让暂停的流恢复发送 |

真实实现还会考虑本轮写入的目标大小。排查发送停顿时，可以直接看 [writing.cc 中的两个分支](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/writing.cc#L495-L506)，它们分别记录连接窗口和流窗口导致的停顿。

------

## 六、有了流量控制，发送队列还会撑爆内存吗？

回到第二课的 [Send() 函数](../day-023-bidi-reactor/README.md#52-业务线程提交消息)。

```cpp
send_queue_.push_back(std::move(msg));

TryStartWriteLocked();
```

如果 `OnWriteDone` 一直没有回来，`writing_` 就一直是 `true`，后续调用 `TryStartWriteLocked()` 都会直接返回。

但请注意，**上面那句 `push_back()` 仍然在执行。**

```text
业务线程        A   B   C   D   E   F  ...
               |   |   |   |   |   |
               v   v   v   v   v   v
发送队列      [ A | B | C | D | E | F ]  持续增长
               |
           StartWrite(A)
               |
           等待窗口更新
```

HTTP/2 已经限制了网络上的发送量。问题出在业务线程还在不断生产新消息。

### 6.1 发送缓冲区满了怎么办？

在 [课程实验一](code/flow_scenarios.cpp#L54-L97) 中，我们连续尝试写入 8 次，每次 64 B。流窗口为 128 B，每条流的发送缓冲区上限为 192 B，客户端暂时不读。

| 写入第几批 | 本批发出 | 发送缓冲区积压 | 发生了什么 |
|---|---:|---:|---|
| 1 | 64 B | 0 B | 正常发送 |
| 2 | 64 B | 0 B | 流窗口耗尽 |
| 3 | 0 B | 64 B | 开始积压 |
| 4 | 0 B | 128 B | 继续积压 |
| 5 | 0 B | 192 B | 缓冲区已满 |
| 6～8 | 0 B | 192 B | 拒绝接收新数据 |

为什么第 2 次窗口就用完了，直到第 6 次才拒绝写入？

因为**窗口决定还能往网络上发多少，缓冲区上限决定本地还愿意存多少。**

客户端恢复读取后，实验最终收到了 `128 + 192 = 320 B`，正好是成功接收的前 5 批。

`kBackpressureFull` 是课程模拟器为 [enqueueWrite()](code/flow_control.cpp#L31-L44) 设计的返回值。真实 Callback API 的 `StartWrite()` 返回 `void`，需要我们自己限制业务队列。

### 6.2 如何改进第二课的代码？

以软件列表为例，先把队列限制为 64 批，并区分“暂时放不下”和“会话已经结束”。

```cpp
enum class SendResult { Accepted, Full, Stopped };

SendResult TrySend(Batch&& batch)
{
    std::lock_guard lock(mutex_);

    if (stopping_) return SendResult::Stopped;
    if (send_queue_.size() >= 64) return SendResult::Full;

    send_queue_.push_back(std::move(batch));
    TryStartWriteLocked();
    return SendResult::Accepted;
}
```

注意，只有成功入队时才移动 `batch`。如果队列满了，调用方手里仍然保留着这一批数据。

假设软件列表是从数据库分页读取的。收到 `Full` 后，生产者暂停查询下一页。等写完成回调释放了队列空间，再通知生产者重试当前批次。收到 `Stopped` 则结束任务。

这样，客户端读取变慢，最终就能让服务端的数据库查询也慢下来。

这就是**背压（Backpressure）**。

如果每批大小相差很大，还要限制队列总字节数。客户端也一样，如果不断调用 `StartRead()`，把消息塞进一个无界的业务队列，积压就会转移到客户端。

------

## 七、运行课程实验

在 Linux 或 WSL2 下，从仓库根目录执行。

```bash
cd step2/week-04-grpc/day-026-stream-flow-control
cmake -S code -B build
cmake --build build --parallel
(cd build && ctest --output-on-failure)
./build/day026_stream_flow_control all
```

这三个场景使用 C++20 在进程内模拟 HTTP/2 流量控制，无需安装 gRPC。

| 场景 | 重点观察 |
|---|---|
| `fast-vs-slow` | 快读和慢读时，发送缓冲区峰值分别为 64 B 和 192 B |
| `multiplex-window` | Stream 1 停止读取时，Stream 3 在什么条件下也会停住 |
| [`window-errors`](code/flow_scenarios.cpp#L181-L217) | 第一次读 32 B 不更新，第二次累计到 64 B 才更新窗口 |

实验里的 [64 B 更新阈值](code/flow_control.cpp#L103-L119) 是人为设置的。读第三组日志时留意，模拟器把零增量也标为 `FLOW_CONTROL_ERROR`。[RFC 9113 第 6.9 节](https://www.rfc-editor.org/rfc/rfc9113.html#section-6.9) 规定零增量属于 `PROTOCOL_ERROR`，窗口累加溢出属于 `FLOW_CONTROL_ERROR`。

------

## 本节课总结

今天最需要分清的是三个限制。

| 限制 | 解决的问题 |
|---|---|
| Stream Window | 单条 RPC 还能发送多少数据 |
| Connection Window | 多条 RPC 共享的连接还能发送多少数据 |
| 业务队列上限 | 网络发送变慢时，业务层最多积压多少数据 |

最后留一道思考题。

假设一条双向流的两端都决定先把自己的数据全部写完，再开始读取对方的数据。

如果双方的数据都足够大，大到各自的发送窗口耗尽，而两边都在等待最后一次 `OnWriteDone` 才调用 `StartRead`，接下来会发生什么？
