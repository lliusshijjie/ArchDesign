# gRPC 第七课 · 有预算的双向 RPC

对应周复盘实验 [Day 28 · Streaming RPC Lab](code/) · [双向 RPC 完整生命周期图](#本周总结)

今天我们从一次双向调用的日志开始。为了方便阅读，只保留几个关键事件。

```text
Client    已发送 3 条请求，StartWritesDone()
Server    已返回 6 条响应，处理成功
Client    收到第 6 条响应
Client    OnReadDone(false)
```

客户端在等最后一个回调。

```cpp
void OnDone(const grpc::Status& status) override;
```

100 ms 过去了，`OnDone` 仍然没有执行。

服务端已经结束，客户端连最后一次读完成回调都收到了。**这条 RPC 还在等什么？**

我们先把这 3 条请求跟一遍。

------

## 一、从第一条请求到最后一条响应

打开 [review_scenarios.cpp · 实验一](code/review_scenarios.cpp#L22-L88)。

客户端在同一条双向流上依次发送 `order-1`、`order-2`、`order-3`。服务端每收到一条请求，就返回两条消息，分别带上 `:ack-a` 和 `:ack-b`。

```text
Client                                          Server
   |                                               |
   |---------------- order-1 --------------------->|
   |---------------- order-2 --------------------->|
   |---------------- order-3 --------------------->|
   |---------------- END_STREAM ------------------>|
   |                                               |
   |  关闭写方向                                    |  取出 3 条请求
   |                                               |
   |<--------------- order-1:ack-a ----------------|
   |<--------------- order-1:ack-b ----------------|
   |<--------------- order-2:ack-a ----------------|
   |<--------------- order-2:ack-b ----------------|
   |<--------------- order-3:ack-a ----------------|
   |<--------------- order-3:ack-b ----------------|
   |<--------------- grpc-status = 0 --------------|
```

这是本次实验的交互顺序。双向流也允许服务端收到第一条请求后立即回复。

先看客户端半关闭的地方。

```cpp
ep.clientHalfClose(1);
```

执行完这一行，客户端再发送 `"after-close"`，会立即得到 `kStreamClosed`。

这个时候服务端调用 `serverSawClientEof(1)`，会返回 `true` 吗？

看一下[它的实现](code/budgeted_rpc_engine.cpp#L85-L93)。

```cpp
return s.client_half_closed && s.server_deframer.queuedMessages() == 0;
```

客户端已经声明后面没有新消息了，但服务端队列里还有 3 条请求。只有把这 3 条都取走，服务端才会看到 EOF。

接下来服务端把 6 条响应放入发送缓冲区，调用 `serverFinish(1, LabStatusCode::kOk)`。

此时客户端收到了几条响应？

**一条都没有。** 看[第 55～60 行](code/review_scenarios.cpp#L49-L60)，第一次负责传输数据的 `pumpServerToClient()` 还在后面。

------

## 二、6 条消息，为什么恰好发了 6 个 DATA 帧？

运行第一个场景，得到下面这行日志。

```text
[healthy stream=1] replies=6 data_frames=6 window_updates=1 status=OK
```

是不是每条消息刚好对应一个 DATA 帧？

我们把前两条响应拆开看看。实验直接用字符串作为消息体，省去了 Protobuf 序列化。

```text
order-1:ack-a      13 B
gRPC 消息头         5 B
合计               18 B
```

一共 6 条，正好是 108 B。实验把每帧载荷上限缩小到 20 B，流窗口为 160 B，连接窗口为 512 B。

```text
DATA 1   [ 消息 1，完整 18 B ][ 消息 2 的前 2 B ]
DATA 2   [ 消息 2，剩余 16 B ][ 消息 3 的前 4 B ]
DATA 3   [ 消息 3，剩余 14 B ][ 消息 4 的前 6 B ]
  ...
DATA 6   [ 消息 6，剩余  8 B ]
```

第一个 DATA 帧甚至只装下了第二条消息 **5 字节消息头的前 2 个字节**。

所以这次出现两个 6，原因很简单。

```text
业务消息数       108 / 18 = 6
DATA 帧数        108 / 20 = 5 帧余 8 B，还需要第 6 帧
```

现在再加一个条件。客户端每轮最多读取 32 B。第一轮能取出几条消息？

### 沿着客户端的三步操作看

```cpp
ep.pumpServerToClient();
ep.clientConsumeWire(1, 32);

while (ep.clientPopMessage(1, msg)) {
    got.push_back(msg);
}
```

[第一步](code/budgeted_rpc_engine.cpp#L137-L181)把服务端的待发字节切成 DATA 帧，取出帧载荷，放进客户端接收缓冲区。窗口足够，第一轮就发完了全部 108 B。

[第二步](code/budgeted_rpc_engine.cpp#L183-L209)从接收缓冲区取最多 32 B，交给[解帧器](code/lab_framing.cpp#L63-L119)。它保留上次没拼完的消息。

[第三步](code/budgeted_rpc_engine.cpp#L211-L221)才把拼好的完整消息交给业务代码。

| 轮次 | 本轮读取 | 累计读取 | 累计拼出 | 下一条消息已收到 |
|---|---:|---:|---:|---:|
| 1 | 32 B | 32 B | 1 条 | 14 B |
| 2 | 32 B | 64 B | 3 条 | 10 B |
| 3 | 32 B | 96 B | 5 条 | 6 B |
| 4 | 12 B | 108 B | 6 条 | 0 B |

如果在第一轮打断点，你会发现 `snapshot(1).pending_lpm_bytes` 竟然是 **9**，怎么又少了 5 B？

第二条消息的头已经解析完了，长度 13 保存在 `expected_len_` 里。[pendingBytes()](code/lab_framing.hpp#L44) 只统计还留在缓冲区里的字节，所以看到的是 `14 - 5 = 9 B` 的正文。

顺便看一下日志里的 `window_updates=1`。实验每累计消费 48 B 才更新流窗口。前两轮累计 64 B，更新一次并重新计数。后两轮加起来只有 44 B。

------

## 三、到底是谁触发了 OnDone？

先看课程模拟器，再看真实的 gRPC C++。

### 3.1 模拟器还在等最后一条消息被取走

打开 [tryCompleteClientAfterDrain()](code/budgeted_rpc_engine.cpp#L286-L300)。对于正常结束的流，服务端已经调用 `serverFinish()` 之后，还要检查三个地方。

```cpp
if (s.s2c_send_buf.empty() &&
    s.s2c_wire_recv_buf.empty() &&
    s.client_deframer.queuedMessages() == 0) {
    // 检查是否残留半条消息，关闭流，执行清理和完成回调
}
```

把这三个条件放回刚才的例子。

| 观察时点 | 服务端待发 | 客户端未读 | 已拼好未取走 | `on_done_count` |
|---|---:|---:|---:|---:|
| `serverFinish(OK)` 返回 | 108 B | 0 B | 0 条 | 0 |
| 第一次传输完成 | 0 B | 108 B | 0 条 | 0 |
| 第四轮读完，尚未取最后一条 | 0 B | 0 B | 1 条 | 0 |
| 取出最后一条消息 | 0 B | 0 B | 0 条 | 1 |

最后是谁发现这三个条件都满足了？

```cpp
const bool got = s.client_deframer.popMessage(out_msg);
tryCompleteClientAfterDrain(s);
return got;
```

是最后一次 `clientPopMessage()`。它已经把第 6 条消息移到 `out_msg`，接着**同步执行完成回调**，最后才返回给调用者。

你可以把 `std::vector<std::string> got;` 移到 `openStream()` 之前，在 `on_done` 里打印 `got.size()`。这时结果仍然是 **5**，因为第 6 次 `got.push_back(msg)` 还没执行。

### 3.2 真实的客户端 Reactor 还在等什么？

开头的日志来自另一组真实的 gRPC C++ 1.51.1 实验。客户端使用 `ClientBidiReactor`，由外部线程提交 3 次写操作，每次都等待上一次写完成。

还记得[第二课的 Hold](../day-023-bidi-reactor/README.md#91-addhold) 吗？

```cpp
stub->async()->Session(&ctx, this);
AddHold();             // 外部线程还会发起写操作
StartRead(&in);
StartCall();
```

这次我们故意让外部线程晚一点归还 Hold。服务端读到 EOF 后发送 6 条响应并返回 OK。客户端每读到一条就继续发起下一次读，直到 `OnReadDone(false)`。

```text
客户端收到 6 条响应，读方向结束，写方向也已半关闭

外部线程                                   客户端 Reactor
   |                                           |
   |    保留 1 个 Hold，再等 100 ms             |  OnDone 尚未执行
   |                                           |
   |---- RemoveHold() ------------------------>|
   |                                           |  OnDone(OK)
```

打开真实源码 [AddHold / RemoveHold](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/client_callback.h#L577-L580) 和 [MaybeFinish()](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/client_callback.h#L635-L656)。

外部 Hold 和在途回调共用 `callbacks_outstanding_` 计数器。最后一次减计数使它变为 0 时，框架才会安排 `OnDone`。

**如果外部线程等 `OnDone` 通知自己退出，退出时才调用 `RemoveHold()`，两边就会一直互相等待。**

实际写代码时，外部发送者确定不会再发起操作就应归还 Hold，正常结束和异常退出都要覆盖。这里的 100 ms 只是为了观察现象，等待发生在外部线程里。

课程模拟器没有实现 Reactor 的并发回调和 Hold 计数。上面的三个队列条件方便我们追踪数据，真实 [Callback API](https://grpc.io/docs/languages/cpp/best_practices/#callback-streaming-api) 要按在途操作、回调和 Hold 的生命周期来管理对象。

------

## 四、如果客户端一直不读呢？

[实验二](code/review_scenarios.cpp#L91-L169)在同一连接上打开两条流。Stream 3 停止读取，Stream 1 正常收发。

服务端连续向 Stream 3 写入 8 条消息，每条正文 35 B，加上消息头正好 40 B。每写完一条就尝试发送。

```text
[isolation] s3_backpressure=3 s3_peak_buf=104B s1_healthy_replies=3 s3_drained=5 s3_wu=4
```

缓冲区明明限制为 128 B，为什么积压到 104 B 就开始拒绝写入了？

| 第几次写 | 本次发出 | 剩余流窗口 | 服务端积压 |
|---|---:|---:|---:|
| 1 | 40 B | 56 B | 0 B |
| 2 | 40 B | 16 B | 0 B |
| 3 | 16 B | 0 B | 24 B |
| 4 | 0 B | 0 B | 64 B |
| 5 | 0 B | 0 B | 104 B |
| 6～8 | 0 B | 0 B | 104 B |

第 6 条进来时，只剩 24 B 空间。[serverSendMessage()](code/budgeted_rpc_engine.cpp#L105-L122) 按整条消息决定是否接收，放不下 40 B 就返回 `kBackpressureFull`。

注意两个不同的粒度。第 3 条消息可以**只发出 16 B**，第 6 条消息却不能**只入队 24 B**。

此时连接窗口还剩 `512 - 96 = 416 B`，所以 Stream 1 的 3 条响应都能正常发出。Stream 3 恢复读取后，也收齐了已经接受的 5 条。被拒绝的 3 条需要生产者自行处理。

这也回答了第五课的思考题。如果一条双向流的两端都坚持写完再读，双方的发送窗口又都耗尽了，就可能出现[循环等待](https://grpc.io/docs/guides/flow-control/#overview)。

```text
客户端等写完成  --->  需要服务端继续读
      ^                       |
      |                       v
客户端还没读    <---  服务端也在等写完成
```

所以第二课启动调用时就挂出 `StartRead()`，让读写两条路径独立推进。同一时刻可以有一个读和一个写在途。

------

## 五、窗口耗尽时，Deadline 到了怎么办？

[实验三](code/review_scenarios.cpp#L172-L231)把 Stream 5 的流窗口改成 64 B，截止时间设为 60 ms。服务端写入 4 条消息，每条仍是 40 B，客户端一直不读。

```text
                    4 × 40 B = 160 B
                           |
              +------------+------------+
              |                         |
          已发出 64 B                待发送 96 B
          客户端未读                 流窗口为 0
```

如果此时沿用正常结束的条件，等发送缓冲区排空再执行清理，会发生什么？

客户端已经放弃等待，可能永远不会再读了。

所以模拟器给异常结束单独留了一条路径。实验休眠约 75 ms 后调用 [checkDeadlines()](code/budgeted_rpc_engine.cpp#L223-L234)，发现已超过 60 ms 的预算。

```text
Stream 5 超时 ----> cancelStream(DEADLINE_EXCEEDED) --+
                                                     |
Stream 7 主动取消 -> cancelStream(CANCELLED) ---------+
                                                     |
                                              标记流已关闭
                                              归还连接窗口额度
                                              清空待发和未读字节
                                              runCleanupOnce()
                                              fireOnDoneOnce()
```

Stream 7 连续取消两次，第二次在[入口检查](code/budgeted_rpc_engine.cpp#L236-L258)就返回了。日志中的 `rst_frames=2` 是两条流的累计值，每条流各一次。

这里的 `cancelStream()` 只是进程内模拟。真实 Reactor 收到取消通知时，在途写操作可能仍然引用消息对象，要等 `OnWriteDone` 归还缓冲区。参见[第四课](../day-025-deadline-cancellation/README.md)。

### 取消一条慢流，连接窗口应该补回多少？

在[回归实验 `cancel-window`](code/review_scenarios.cpp#L293-L324) 中，我们在同一条连接上连续取消 8 条慢流。最后打开 Stream 17，发送一条 `"ok"`。加上消息头，只需要 7 B。

```text
          每次取消后的连接窗口（B）           Stream 17
修复前    448 384 320 256 192 128  64   0     发出 0 B
修复后    512 512 512 512 512 512 512 512     发出 7 B，收到 ok
```

回头看那 160 B。只有已经发出的 64 B 扣过连接窗口。取消时，客户端丢弃这 64 B，就可以把额度还给连接。服务端积压的 96 B 从未发出，清空即可。

如果客户端已经读了一部分呢？看[两条流交错读取的例子](code/review_scenarios.cpp#L326-L350)。两条流各发 40 B，更新阈值是 48 B。

| 操作 | Stream 1 未读 | Stream 3 未读 | 连接窗口 |
|---|---:|---:|---:|
| 共发出 80 B | 40 B | 40 B | 432 B |
| 分别读取 32 B 和 16 B | 8 B | 24 B | 480 B |
| 取消 Stream 1 | 0 B | 24 B | 488 B |
| 取消 Stream 3 | 0 B | 0 B | 512 B |

注意第二行。两条流各自都没读满 48 B，连接却已经累计读了 `32 + 16 = 48 B`，触发了一次连接窗口更新。取消 Stream 1 时，只能再补回未读的 **8 B**。如果把流计数器里的 32 B 加回去，就重复计算了。

所以 [cancelStream()](code/budgeted_rpc_engine.cpp#L247-L264) 在清空缓冲区之前，先把本流丢弃的未读字节并入连接计数器，再立即归还整条连接上尚未通告的额度，并将连接计数器清零。

```cpp
conn_s2c_unannounced_ += static_cast<int64_t>(s.s2c_wire_recv_buf.size());
flushConnectionWindowUpdate();
```

------

## 六、连接断开后，剩下的请求怎么办？

[实验四](code/review_scenarios.cpp#L233-L291)把第六课的提交边界接了进来。

| 故障位置 | 实验结果 |
|---|---|
| `idempotent-query` 在收到初始响应头前失败 | 新建一条流，第 2 次得到 `query-ok` |
| `debit-account` 在收到初始响应头后失败 | 只尝试 1 次，返回 `UNAVAILABLE` |

[RetryBidiClient](code/budgeted_rpc_engine.cpp#L331-L355) 只演示这条判断。实验每次尝试都创建新端点，真实 gRPC 的多次尝试仍要共用原来的 Deadline。

现在可以回答上一课的问题了。双向流发了 100 个请求，已收到 80 个响应，剩下的 20 个能自动补发吗？

收到第一条响应时，这条 RPC 就已经越过了重试提交边界。更重要的是，**gRPC 知道这是一条流，只有业务层知道哪 20 个 `request_id` 还在等待。**

```text
旧流 OnDone(UNAVAILABLE)
        |
        +-- 已完成的 80 个请求    回调已取走
        |
        +-- 尚未完成的 20 个请求  从旧会话的 pending_requests 取出
                  |
                  +-- 只读查询      检查剩余时间，决定是否重新查询
                  +-- 创建安装任务  用原 operation_id 查询结果或幂等重试
                  +-- 无法确定结果  告知调用方结果未知，避免重复执行
```

这里的 `pending_requests` 和第二课的发送队列有个重要区别。一条请求在 `OnWriteDone(true)` 时就可以移出发送队列，但它的业务回调还要保留到收到对应结果、超时或会话结束。

------

## 七、运行课程实验

在 Linux 或 WSL2 下，从仓库根目录执行。

```bash
cd step2/week-04-grpc/day-028-streaming-rpc-lab
cmake -S code -B build
cmake --build build --parallel
(cd build && ctest --output-on-failure)
./build/day028_streaming_rpc_lab all
```

仓库中的 C++20 模拟器在进程内完成成帧和解帧，重点模拟服务端到客户端的流控，无需安装 gRPC。上面的真实 Hold 对照是额外验证。

| 单独运行的参数 | 建议打断点的位置 |
|---|---|
| `half-close-healthy` | [clientPopMessage](code/budgeted_rpc_engine.cpp#L218-L220)，看第 6 条消息何时触发完成回调 |
| `slow-reader-isolation` | [serverSendMessage](code/budgeted_rpc_engine.cpp#L115-L121)，看第 6 次写入为什么被拒绝 |
| `deadline-and-cancel` | [cancelStream](code/budgeted_rpc_engine.cpp#L236-L258)，对比取消前后的缓冲区和连接窗口 |
| `retry-commit` | [RetryBidiClient::execute](code/budgeted_rpc_engine.cpp#L331-L355)，看第二次尝试有没有开始 |
| `cancel-window` | [flushConnectionWindowUpdate](code/budgeted_rpc_engine.cpp#L260-L264)，检查取消慢流后新流能否正常收发 |

------

## 本周总结

在同一条双向流上，客户端发出 3 条请求，收到 6 条响应。`OnWriteDone`、`OnReadDone` 和 `OnDone` 分别会执行几次？

### 1. 从 StartCall 到 OnDone

沿用实验一的收发顺序，假设两端都使用 C++ Callback API。客户端由外部线程发起写操作，服务端读完全部请求后再回复。下面是一种可能的回调顺序。

```text
ClientBidiReactor                 HTTP/2                  ServerBidiReactor
                        |          1. 启动调用          |
ctx.set_deadline(...)   |                               |
绑定 Reactor，AddHold() |                               |
StartRead()             |                               |
StartCall()             |--- HEADERS / grpc-timeout --->|  StartRead()
                        |                               |
                        |       2. 写入 3 条请求        |
StartWrite()            |---------- order-1 ----------->|  OnReadDone(true)
OnWriteDone(true)       |                               |  StartRead()
StartWrite()            |---------- order-2 ----------->|  OnReadDone(true)
OnWriteDone(true)       |                               |  StartRead()
StartWrite()            |---------- order-3 ----------->|  OnReadDone(true)
OnWriteDone(true)       |                               |  StartRead()
                        |                               |
                        |        3. 客户端半关闭        |
StartWritesDone()       |--------- END_STREAM --------->|  OnReadDone(false)
OnWritesDoneDone(true)  |                               |
RemoveHold()            |                               |
                        |                               |
                        |       4. 读回 6 条响应        |
提交当前尝试            |<------ Initial Metadata ------|  StartWrite()
OnReadDone(true)        |<------- order-1:ack-a --------|
StartRead()             |                               |  OnWriteDone(true)
OnReadDone(true)        |<------- order-1:ack-b --------|  StartWrite()
StartRead()             |                               |  OnWriteDone(true)
OnReadDone(true)        |<------- order-2:ack-a --------|  StartWrite()
StartRead()             |                               |  OnWriteDone(true)
                        |--- WINDOW_UPDATE（按需） ---->|
OnReadDone(true)        |<------- order-2:ack-b --------|  StartWrite()
StartRead()             |                               |  OnWriteDone(true)
OnReadDone(true)        |<------- order-3:ack-a --------|  StartWrite()
StartRead()             |                               |  OnWriteDone(true)
OnReadDone(true)        |<------- order-3:ack-b --------|  StartWrite()
StartRead()             |                               |  OnWriteDone(true)
                        |                               |
                        |          5. 结束调用          |
                        |<- grpc-status=0, END_STREAM --|  Finish(OK)
OnReadDone(false)       |                               |
OnDone(OK)              |                               |  OnDone()
```

服务端调用 `Finish(OK)`，最终状态随 Trailers 发回。现在数一数左边的客户端回调。

- **3 次 `OnWriteDone(true)`**。每次写完成后才能复用这条消息的缓冲区。半关闭有单独的 `OnWritesDoneDone` 回调。
- **7 次 `OnReadDone`**。前 6 次拿到消息，第 6 条取完还要再读一次，最后一次才得到 `false`。
- **1 次 `OnDone(OK)`**。最终状态由它交给客户端。两端各自完成清理，谁先收到 `OnDone` 没有固定顺序。

图里客户端一开始就挂出了 `StartRead()`。即使服务端在收到 `order-1` 后立即回复，客户端也能一边读响应，一边继续发 `order-2`。同一时刻可以有一个读和一个写在途。`StartWritesDone()` 只关闭客户端的写方向，已经挂出的读仍然有效。

### 2. 图里的一条箭头，到了网络上是什么样？

以 `order-1:ack-a` 为例，跟着服务端的一次写操作走到客户端的读回调。

```text
Server  StartWrite(&reply)
              |
        Protobuf 序列化
              |
        加上 5 B 的 gRPC 消息头，进入发送缓冲区
              |
              v
        计算本帧能发送的字节数 <----------------------+
              |                                       |
              |  min(待发字节, 单帧上限,              |
              |      流窗口, 连接窗口)                |
              |                                       |
              +-- 窗口耗尽，等待 WINDOW_UPDATE -------+
              |
              v
        发送 DATA 帧，同时扣减两级窗口
              |
        TCP 连接传输
              |
              v
Client  解析 HTTP/2 帧，按 Stream ID 分发 DATA 载荷
              |
        按消息头中的长度拼出完整消息
              |
        Protobuf 反序列化
              |
        OnReadDone(true) --> 业务层处理响应
```

时序图中的一条消息可以跨多个 DATA 帧，一个 DATA 帧也可以包含多条消息的字节。实验一直接用字符串做消息体，省去了图中的 Protobuf 序列化和反序列化。

图里的 `WINDOW_UPDATE` 按需发送，和业务回调没有一一对应关系。实验一的 6 条响应合计 108 B，初始流窗口有 160 B，所以这次服务端能一口气发完，途中无需等待窗口更新。

### 3. 如果中途发生异常呢？

```text
一次 RPC，共用一个 Deadline
    |
    +-- 本地截止时间到 --------> DEADLINE_EXCEEDED
    |
    +-- TryCancel() 生效 ------> CANCELLED
    |
    +-- 某次尝试返回 UNAVAILABLE
             |
             +-- 已收到初始响应头，或重试缓存超限
             |       |
             |       +-- 当前尝试已提交，返回错误
             |
             +-- 尚未提交
                     |
                     +-- 策略、次数、节流或服务端限制 ----> 停止重试
                     |
                     +-- 允许重试，按退避或服务端指示等待
                              |
                              +-- 仍有时间 ----> 新建 Stream，从头重放
                              +-- 预算耗尽 ----> DEADLINE_EXCEEDED
```

回到上面的时序图。假设刚收到 `order-1:ack-a` 就断线，gRPC 能换条流继续收剩下的 5 条吗？

**不能。** 客户端收到初始响应头时就已经提交了这次尝试。即使在提交前满足重试条件，框架重放的也是已缓存的请求历史。业务层要从中断位置继续，需要自己记录进度并处理重复请求。

### 4. 取消之后，谁负责释放对象？

服务端收到 `OnCancel()` 时，先通知业务线程停止工作。已经发起的读写仍会有完成回调。若还有普通写在途，要等 `OnWriteDone` 归还消息缓冲区，再调用 `Finish()`。整个调用只允许提交一次 `Finish()`。

无论正常结束、超时还是取消，客户端都要等下面三个条件满足，才能执行 `OnDone`。

```text
    最终状态就绪       在途操作和回调结束       外部 Hold 全部归还
          |                    |                       |
          +--------------------+-----------------------+
                               |
                        OnDone(status)
                           只执行一次
                               |
                 完成剩余业务回调，释放资源
```

图中有外部线程负责发送，所以客户端在 `StartCall()` 前调用 `AddHold()`，外部线程确定不再发起操作时调用 `RemoveHold()`。开头那次实验特意推迟了 `RemoveHold()`，所以第 7 次读回调已经结束，`OnDone` 还在等。

### 5. 回看前六课

| 课程 | 沿着这次调用看什么 |
|---|---|
| [第一课 · 消息成帧](../day-022-proto-and-framing/README.md) | 收到半条响应时，怎样知道还差多少字节 |
| [第二课 · 异步 Reactor](../day-023-bidi-reactor/README.md) | 哪个回调归还消息缓冲区，哪个回调允许释放 Reactor |
| [第三课 · 半关闭与最终状态](../day-024-half-close-and-status/README.md) | 为什么客户端写完了，还能收到 6 条响应 |
| [第四课 · Deadline 与取消](../day-025-deadline-cancellation/README.md) | 调用方放弃等待时，服务端怎样停下正在执行的工作 |
| [第五课 · HTTP/2 流量控制](../day-026-stream-flow-control/README.md) | 写不动时，应该检查哪两个窗口 |
| [第六课 · 重试与提交边界](../day-027-retry-commit-boundary/README.md) | 在哪一步之前，框架还有机会换条流重试 |

最后，把这次调用放回整条连接里。假设两个 RPC 都只尝试了一次。

```text
                      一条 TCP 连接
                            |
            +---------------+---------------+
            |                               |
      Stream 1 · 订单会话              Stream 3 · 策略查询
            |                               |
     +------+------+                    仍在通信
     |             |
  3 条请求      6 条响应
     |             |
     +------+------+
            |
       OnDone(OK)
```

**一条消息写完、一次 RPC 结束、整条连接关闭，是三个不同的时点。** Stream 1 的客户端已经收到 `OnDone(OK)`，Stream 3 仍然可以沿用这条连接收发数据。

### 排查双向流停顿

以后排查一条双向流，可以先问一句，**现在到底在等谁？**

| 现象 | 先检查哪里 |
|---|---|
| 一条消息还没拼完 | 消息头声明的长度和已经收到的字节 |
| 写完成回调迟迟没到 | 两级窗口和对端是否还在读 |
| 服务端一直等下一条请求 | 客户端有没有半关闭写方向 |
| 读写都结束却没有 `OnDone` | 在途回调和外部 Hold |
| RPC 已经结束却还有人等 | `pending_requests` 里剩下的业务回调 |

最后这一步最容易遗漏。框架只会为这条 RPC 调用一次 `OnDone`，而我们自己的代码要让每一个仍在等待结果的调用者都有着落。
