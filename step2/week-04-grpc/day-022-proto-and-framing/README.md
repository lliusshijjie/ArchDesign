# Day 22 · gRPC 第一课：Proto 接口与消息成帧

对应课程：[Day 22 · Proto 接口与消息成帧](/D:/my_project/ArchDesign/step2/week-04-grpc/day-022-proto-and-framing/README.md)

今天我们先解决一个最基础的问题。

**当你调用一次 gRPC 接口时，一个 C++ 对象是如何变成网络上的一串二进制数据，又如何在另一台机器上还原成对象的？**

这节课主要涉及四个知识点。

- Protobuf 如何实现序列化。
- gRPC 为什么需要额外的 5 字节消息头。
- HTTP/2 如何传输和复用消息。
- 接收端如何通过状态机还原完整消息。

------

## 一、从一个实际业务需求开始

假设现在需要开发一个订单系统，客户端需要持续向服务端上报订单事件。

我们先定义一个 C++ 结构体。

```
struct OrderEvent {
    uint64_t seq;           // 订单序号
    std::string symbol;     // 交易品种
    int64_t price_ticks;    // 价格
    std::string payload;    // 附加数据
};
```

客户端创建两个订单。

```
OrderEvent a{101, "BTC-USDT", -425, "hello"};
OrderEvent b{102, "ETH-USDT", 880, "ok!"};
```

如果使用之前学习过的 Muduo，你可能会考虑这样发送。

```
conn->send(&a, sizeof(a));
```

显然这里存在问题。

`std::string` 内部可能包含指针、长度、容量等信息，直接发送结构体的内存，并不能让另一个进程正确还原字符串。

另外还有：

- 不同平台的字节序。
- 结构体内存对齐。
- 不同编译器的对象布局。
- 不同语言的数据类型。
- 新旧版本字段兼容。

因此，我们首先需要解决**对象如何转换为双方都能理解的字节序列**。

这就是序列化。

而 gRPC 默认使用的序列化方案就是 **Protobuf**。

------

## 二、Protobuf 是如何工作的？

### 2.1 定义通信协议

我们创建一个 `order.proto` 文件。

```
syntax = "proto3";

message OrderEvent {
    uint64 seq = 1;
    string symbol = 2;
    sint64 price_ticks = 3;
    bytes payload = 4;
}

message UploadResult {
    uint64 count = 1;
}

service OrderService {
    rpc Upload(stream OrderEvent)
        returns (UploadResult);
}
```

这里出现了两种重要定义。

| 关键字    | 作用                 | 类比 C++ |
| --------- | -------------------- | -------- |
| `message` | 定义数据结构         | `struct` |
| `service` | 定义服务接口         | 接口类   |
| `rpc`     | 定义远程调用方法     | 成员函数 |
| `stream`  | 表示连续发送多条消息 | 流式读写 |

注意下面这一行。

```
uint64 seq = 1;
```

这里的 `1` 是**字段编号**，用于在二进制数据中标识这个字段。

它也解释了为什么 Protobuf 能够支持一定程度的协议演进。

例如新版本增加字段。

```
message OrderEvent {
    uint64 seq = 1;
    string symbol = 2;
    sint64 price_ticks = 3;
    bytes payload = 4;
    string username = 5;  // 新增字段
}
```

旧版本能够跳过自己不认识的字段。已经投入使用的字段编号则应保持稳定，删除后的编号也不应随意复用。

### 2.2 自动生成 C++ 代码

通过 `protoc` 和 gRPC 插件，可以生成以下文件。

```
order.proto
    │
    ├── order.pb.h
    ├── order.pb.cc
    │
    ├── order.grpc.pb.h
    └── order.grpc.pb.cc
```

前两个负责消息类型和序列化，后两个负责 RPC 接口。

生成代码后，业务层可以这样使用 Protobuf。

```
OrderEvent event;

event.set_seq(101);
event.set_symbol("BTC-USDT");
event.set_price_ticks(-425);

std::string bytes;

// 序列化
event.SerializeToString(&bytes);
```

接收端则可以这样还原。

```
OrderEvent event;

if (event.ParseFromString(bytes)) {
    std::cout << event.seq();
    std::cout << event.symbol();
}
```

在正常的 gRPC 调用中，这些序列化和反序列化操作由框架自动完成。

------

## 三、深入理解 Protobuf 的二进制格式

这一部分是今天第一个重点。

为了便于理解，我们先把消息简化到只有一个字段。

```
message OrderEvent {
    uint64 seq = 1;
}
```

创建一个对象。

```
OrderEvent event;
event.set_seq(101);
```

你猜一下，序列化后占多少字节？

`uint64_t` 在 C++ 中占 8 字节。

但这里 Protobuf 序列化后只占 **2 字节**。

```
08 65
```

我已经用本机的 Protobuf 库实际验证了这个结果。

### 3.1 第一个字节代表什么？

Protobuf 通常按照下面的形式编码字段。

```
┌──────────────┬──────────────────┐
│     Tag      │      Value       │
└──────────────┴──────────────────┘
```

其中 Tag 的计算公式为：

```
tag = (field_number << 3) | wire_type;
```

常见的 Wire Type 如下。

| Wire Type | 编码方式  | 常见类型                |
| --------- | --------- | ----------------------- |
| 0         | Varint    | int32、uint64、bool     |
| 1         | 64 位定长 | double、fixed64         |
| 2         | 长度前缀  | string、bytes、嵌套消息 |
| 5         | 32 位定长 | float、fixed32          |

对于我们的 `seq`：

```
field_number = 1;
wire_type = 0;

tag = (1 << 3) | 0;
    = 8;
    = 0x08;
```

所以：

```
08             65
│              │
字段1，Varint    数值101
```

### 3.2 为什么 uint64 只需要一个字节表示数值？

因为 Protobuf 使用了 **Varint 可变长度整数编码**。

每个字节的最高位表示是否还有后续字节，剩余 7 位保存数值。

```
┌─────┬───────────────────────┐
│ 1bit│         7bit          │
├─────┼───────────────────────┤
│继续位│        数值数据         │
└─────┴───────────────────────┘
```

| 数值范围       | Varint 占用 |
| -------------- | ----------- |
| 0～127         | 1 B         |
| 128～16383     | 2 B         |
| 16384～2097151 | 3 B         |
| 最大 uint64    | 10 B        |

例如 `150`：

```
150 = 10010110（二进制）

低7位    0010110
剩余位   0000001

编码结果

10010110  00000001
   96        01
```

对应课程中的实现非常简洁。

```
void encodeVarint(uint64_t value, std::string& out)
{
    while (value >= 0x80) {
        out.push_back(
            static_cast<char>((value & 0x7F) | 0x80)
        );

        value >>= 7;
    }

    out.push_back(static_cast<char>(value));
}
```

源码位置：[proto_wire.cpp 第 77 行 (line 77)](/D:/my_project/ArchDesign/step2/week-04-grpc/day-022-proto-and-framing/code/proto_wire.cpp#L77)

这种设计利用了业务系统中大量整数取值较小的特点。

### 3.3 字符串如何编码？

再增加一个字段。

```
message OrderEvent {
    uint64 seq = 1;
    string symbol = 2;
}
```

假设：

```
event.set_seq(101);
event.set_symbol("BTC");
```

序列化结果如下，均为十六进制。

```
08 65 12 03 42 54 43
```

逐字节拆解：

```
08  65  12  03  42 54 43
│   │   │   │   └─────── "BTC"
│   │   │   └─────────── 字符串长度 3
│   │   └─────────────── 字段2，Wire Type 2
│   └─────────────────── 数值101
└─────────────────────── 字段1，Wire Type 0
```

可以看到，Protobuf 在网络上传输时，连字段名字 `seq`、`symbol` 都不需要携带。

双方通过 `.proto` 文件提前约定了这些信息。

[Protobuf 官方编码规范](https://protobuf.dev/programming-guides/encoding/)

------

## 四、Protobuf 已经能序列化了，为什么还需要 gRPC 消息头？

这是今天**最关键的问题**。

还记得 Muduo 中学习过的 TCP 粘包与拆包吗？

现在我们发送两条消息。

```
OrderEvent a;
a.set_seq(101);

OrderEvent b;
b.set_seq(102);
```

序列化后分别为：

```
消息 A：08 65
消息 B：08 66
```

假设直接将两条消息连续写入 TCP。

```
conn->send(bytesA);
conn->send(bytesB);
```

接收端可能一次读到：

```
08 65 08 66
```

接下来调用：

```
OrderEvent event;

event.ParseFromString(bytes);
```

你认为会发生什么？

- 解析失败？
- 自动解析出两个对象？
- 只解析第一条？

实际结果是：

```
event.seq() == 102;
```

**解析成功了，但是第一条消息的信息被覆盖了。**

因为 Protobuf 解析器看到的是：

```
08 65    字段1 = 101
08 66    字段1 = 102
```

对于重复出现的单值标量字段，后面的值会覆盖前面的值。

它无法判断这是两条独立消息。

这也是 Protobuf 官方编码规范中定义的 [Last One Wins](https://protobuf.dev/programming-guides/encoding/#last-one-wins) 规则。

### 根本原因

Protobuf 知道一个字段在哪里结束，却没有在顶层消息中记录整个消息的总长度。

所以我们还需要一个机制告诉接收端：

> 接下来有多少字节属于同一条消息。

回想一下 Muduo 中的长度前缀协议，你应该已经知道怎么解决了。

------

## 五、gRPC 的解决方案：5 字节消息头

gRPC 采用 Length-Prefixed Message，简称 LPM。

每条消息前面增加固定的 5 字节。

```
                gRPC Message

┌────────────┬───────────────────┬───────────────────┐
│ 压缩标记    │    消息体长度       │   Protobuf 数据    │
│  1 Byte    │     4 Bytes       │      N Bytes      │
└────────────┴───────────────────┴───────────────────┘
└────────────── 5 Bytes ─────────┘
```

| 字段            | 长度 | 作用                           |
| --------------- | ---- | ------------------------------ |
| Compressed-Flag | 1 B  | 0 表示未压缩，1 表示压缩       |
| Message-Length  | 4 B  | 消息体的传输长度，使用大端序   |
| Message         | N B  | 序列化后的消息体，可能经过压缩 |

还是刚才的两条消息，现在经过 gRPC 封装。

```
消息 A

00  00 00 00 02  08 65
│   └─────────┘  └───┘
│      长度2      消息体
└── 未压缩


消息 B

00  00 00 00 02  08 66
```

即使接收端一次性读到两条完整消息：

```
00 00 00 00 02 08 65 00 00 00 00 02 08 66
```

也可以准确拆分。

```
读取5字节消息头
       ↓
得到长度 2
       ↓
读取2字节消息体
       ↓
反序列化得到 seq=101
       ↓
继续读取5字节消息头
       ↓
反序列化得到 seq=102
```

这与我们之前学习的 Muduo 长度前缀分帧思想是一致的。

### 看一下课程中的 C++ 实现

```
std::string encodeLpm(
    std::string_view payload,
    bool compress)
{
    std::string body = compress
        ? rleCompress(payload)
        : std::string(payload);

    const uint32_t len = body.size();

    std::string out;
    out.reserve(5 + body.size());

    // 第1字节，压缩标记
    out.push_back(compress ? '\x01' : '\x00');

    // 第2～5字节，大端序长度
    out.push_back((len >> 24) & 0xFF);
    out.push_back((len >> 16) & 0xFF);
    out.push_back((len >> 8)  & 0xFF);
    out.push_back(len & 0xFF);

    // 消息体
    out.append(body);

    return out;
}
```

源码位置：[grpc_lpm.cpp 第 59 行 (line 59)](/D:/my_project/ArchDesign/step2/week-04-grpc/day-022-proto-and-framing/code/grpc_lpm.cpp#L59)

这里的 RLE 压缩是课程为了演示压缩机制而实现的简化算法。

实际 gRPC 协议中，具体压缩算法由 `grpc-encoding` 指定。

------

## 六、为什么还要有 HTTP/2 的 9 字节帧头？

学到这里，你可能会产生一个疑问。

gRPC 已经通过 5 字节消息头解决了粘包和拆包问题，为什么还需要 HTTP/2？

因为 gRPC 还需要解决另一个问题。

**如何让多个并发 RPC 调用共享同一条 TCP 连接？**

假设客户端同时调用三个接口。

```
GetUserInfo();
GetOrderInfo();
GetProductInfo();
```

HTTP/2 可以给它们分别分配不同的 Stream ID。

```
GetUserInfo()       Stream 1
GetOrderInfo()      Stream 3
GetProductInfo()    Stream 5
```

这些流的数据可以交错传输。

```
同一条 TCP 连接

┌────────┬────────┬────────┬────────┬────────┐
│Stream 1│Stream 3│Stream 1│Stream 5│Stream 3│
└────────┴────────┴────────┴────────┴────────┘
```

接收端需要知道每一段数据属于哪个 RPC。

于是 HTTP/2 定义了统一的帧格式。

### 6.1 HTTP/2 帧结构

```
  0                   1                   2
  0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3
 ┌───────────────────────────────────────────────┐
 │                 Length (24)                   │
 ├───────────────┬───────────────┬───────────────┘
 │   Type (8)    │   Flags (8)   │
 ├─┬─────────────┴───────────────┴─────────────────┐
 │R│              Stream ID (31)                   │
 ├─┴───────────────────────────────────────────────┤
 │                   Payload                       │
 └─────────────────────────────────────────────────┘
```

共计 9 字节固定帧头。

| 字段          | 长度 | 含义                     |
| ------------- | ---- | ------------------------ |
| Length        | 3 B  | 当前 HTTP/2 帧的载荷长度 |
| Type          | 1 B  | 帧类型                   |
| Flags         | 1 B  | 帧标志                   |
| R + Stream ID | 4 B  | 保留位与流编号           |

常见帧类型：

| 帧类型          | 作用                         |
| --------------- | ---------------------------- |
| `HEADERS`       | 请求头、响应头、最终状态等   |
| `DATA`          | 传输业务数据                 |
| `SETTINGS`      | 协商连接参数                 |
| `WINDOW_UPDATE` | 更新流量控制窗口             |
| `RST_STREAM`    | 中断某条流                   |
| `PING`          | 连接探测                     |
| `GOAWAY`        | 通知对端停止在连接上创建新流 |

参考 [HTTP/2 RFC 9113](https://www.rfc-editor.org/rfc/rfc9113.html#section-4.1)。

### 6.2 两个长度字段分别解决什么问题？

这是非常容易混淆的地方。

| 对比项             | gRPC 消息头          | HTTP/2 帧头        |
| ------------------ | -------------------- | ------------------ |
| 固定长度           | 5 B                  | 9 B                |
| 长度字段           | 4 B                  | 3 B                |
| 描述对象           | 一条完整消息         | 当前帧的载荷       |
| 是否包含 Stream ID | 否                   | 是                 |
| 核心职责           | 消息边界             | 帧边界与多路复用   |
| 对应状态           | 单条流的消息解析状态 | 连接上的帧解析状态 |

**一条 gRPC 消息可以跨越多个 HTTP/2 DATA 帧，一个 DATA 帧也可以包含多条 gRPC 消息。**

这是 [gRPC 官方传输协议](https://github.com/grpc/grpc/blob/v1.72.0/doc/PROTOCOL-HTTP2.md) 明确规定的行为。

------

## 七、动手实验：两条消息如何被拆成六个帧？

现在进入今天课程的核心实验。

源码位置：[framing_scenarios.cpp 第 106 行 (line 106)](/D:/my_project/ArchDesign/step2/week-04-grpc/day-022-proto-and-framing/code/framing_scenarios.cpp#L106)

课程中构造了两条订单消息。

```
const OrderEvent e1{
    101, "BTC-USDT", -425,
    std::string(41, 'A')
};

const OrderEvent e2{
    102, "ETH-USDT", 880,
    "ok!"
};
```

经过 Protobuf 序列化和 gRPC 封装：

```
消息 A：5B + 58B = 63B
消息 B：5B + 20B = 25B

总计 88B
```

为了便于观察，实验人为限制每个 DATA 帧最多携带 16 字节数据。实际 HTTP/2 默认最大帧载荷为 16 KiB。

下面可以逐帧观察接收端的处理过程，尤其注意第 4 个和第 5 个 DATA 帧。

​    

### 为什么第 4 帧最值得关注？

前三个 DATA 帧总共传输了 48 字节。

第一条消息总长 63 字节，因此第 4 帧只需要再提供 15 字节就可以完成第一条消息。

但这个帧携带了 16 字节。

多出来的那一个字节，就是第二条消息的压缩标记。

```
第4个 DATA 帧

┌──────────────────────────────┬──────┐
│      消息 A 剩余 15 字节       │ 00   │
└──────────────────────────────┴──────┘
                                  │
                           消息 B 的第1个字节
```

接收端此时应该完成三件事情：

1. 交付完整的消息 A。
2. 保存消息 B 的第一个字节。
3. 等待后续数据到达，继续解析消息 B。

如果你的代码每收到一个 DATA 帧就直接调用一次 Protobuf 反序列化，这里就会出现问题。

------

## 八、接收端的核心设计：状态机

我们再从 C++ 工程设计的角度看看，如何实现这样的解析器。

源码位置：[grpc_lpm.hpp](/D:/my_project/ArchDesign/step2/week-04-grpc/day-022-proto-and-framing/code/grpc_lpm.hpp)

核心只需要两个状态。

```
enum class State {
    kReadingHeader,
    kReadingPayload
};
```

解析器保存以下成员变量。

```
class LpmDeframer {
private:
    State state_ = State::kReadingHeader;

    uint8_t header_buf_[5]{};
    size_t header_len_ = 0;

    uint32_t expected_len_ = 0;

    std::string payload_buf_;

    std::vector<std::string> messages_;
};
```

这些变量分别记录：

- 当前正在解析消息头还是消息体。
- 消息头已经收到了几个字节。
- 当前消息体预期有多长。
- 当前消息体已经收到了多少数据。
- 已经解析完成的消息。

状态流转如下。

```
          ┌──────────────────┐
          │  ReadingHeader   │◄────────────┐
          └────────┬─────────┘             │
                   │                       │
              收满5字节                     │
                   │                       │
                   ▼                       │
          ┌──────────────────┐             │
          │ 校验长度、压缩标记 │             │
          └────────┬─────────┘             │
                   │                       │
                   ▼                       │
          ┌──────────────────┐             │
          │ ReadingPayload   │             │
          └────────┬─────────┘             │
                   │                       │
              收满消息体                     │
                   │                       │
                   ▼                       │
          ┌──────────────────┐             │
          │    交付完整消息    │─────────────┘
          └──────────────────┘
```

最核心的代码是这一行。

```
const size_t take = std::min(
    size_t{5} - header_len_,
    len - offset
);
```

它计算的是：

```
本次应该读取的字节数
    =
min(还缺多少字节, 当前有多少字节)
```

这样无论底层一次传入 1 字节、10 字节还是 10000 字节，解析逻辑都可以保持一致。

完整实现见 [LpmDeframer::feedBytes() (line 88)](/D:/my_project/ArchDesign/step2/week-04-grpc/day-022-proto-and-framing/code/grpc_lpm.cpp#L88)。

### 更重要的架构设计：每条流拥有独立状态机

假设 Stream 1 还有半条消息没收完，此时 Stream 3 的数据到达。

如果整个连接只维护一个 `LpmDeframer`，两条流的数据就可能被拼接到一起。

正确的设计如下。

```
              TCP Connection
                     │
                     ▼
          Http2ConnectionDemuxer
                     │
          根据 Stream ID 分发
                     │
        ┌────────────┼────────────┐
        ▼            ▼            ▼
     Stream 1     Stream 3     Stream 5
        │            │            │
    Deframer     Deframer     Deframer
        │            │            │
    独立缓冲区     独立缓冲区     独立缓冲区
```

课程中对应的实现：

```
auto [it, inserted] =
    streams_.try_emplace(stream_id, default_lpm_config_);

Http2StreamState& stream = it->second;

stream.deframer.feedBytes(
    reinterpret_cast<const uint8_t*>(payload.data()),
    payload.size()
);
```

源码位置：[http2_framing.cpp 第 168 行 (line 168)](/D:/my_project/ArchDesign/step2/week-04-grpc/day-022-proto-and-framing/code/http2_framing.cpp#L168)

这也是一个非常值得学习的架构设计原则。

**状态应该归属于拥有该状态生命周期的对象。**

在 Muduo 中，我们通常为每个 `TcpConnection` 保存独立的输入缓冲区。

在 HTTP/2 中，还需要进一步为每个 Stream 保存独立的消息解析状态。

------

## 九、生产环境中必须考虑的三个边界问题

### 1. 消息体长度为 0

假设有一条所有字段均为隐式默认值的 proto3 消息。

```
OrderEvent event;
```

它可以被序列化成 0 字节。

经过 gRPC 封装后：

```
00 00 00 00 00
```

这仍然是一条合法的完整消息。

因此，读取完消息头后需要立即处理。

```
if (msg_len == 0) {
    messages_.emplace_back();
}
```

否则解析器可能一直等待根本不存在的消息体。

### 2. 消息长度超过限制

假设接收端配置最大消息长度为 4 MiB。

收到消息头后，如果发现声明长度超过限制，就应该立即拒绝。

```
if (msg_len > config_.max_message_bytes) {
    return fail(LpmStatus::kResourceExhausted);
}

payload_buf_.reserve(msg_len);
```

注意这两段代码的先后顺序。

**先检查长度，再申请内存。**

### 3. 消息还没收完，流就结束了

假设消息头声明有 100 字节数据，但只收到 40 字节，对端就结束了发送。

此时不能直接清空缓冲区并返回成功。

```
LpmStatus LpmDeframer::onEndStream()
{
    if (header_len_ > 0 ||
        state_ == State::kReadingPayload) {
        return fail(
            LpmStatus::kInternalTruncatedMessage
        );
    }

    return LpmStatus::kOk;
}
```

否则业务层可能完全察觉不到最后一条消息已经丢失。

------

## 十、真实 gRPC 源码中是怎么实现的？

课程采用 gRPC `v1.72.0` 作为固定阅读版本。

我核对了上游源码，建议你按照下面的顺序阅读。

| 源码                                                         | 重点关注                              |
| ------------------------------------------------------------ | ------------------------------------- |
| [proto_utils.h](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/impl/proto_utils.h) | Protobuf 类型如何接入 gRPC 序列化接口 |
| [proto_buffer_writer.h](https://github.com/grpc/grpc/blob/v1.72.0/include/grpcpp/support/proto_buffer_writer.h) | 如何向切片缓冲区序列化                |
| [writing.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/writing.cc) | 如何组织发送数据                      |
| [parsing.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/parsing.cc) | HTTP/2 帧解析与分发                   |
| [frame_data.cc](https://github.com/grpc/grpc/blob/v1.72.0/src/core/ext/transport/chttp2/transport/frame_data.cc#L75) | **5 字节消息头解析与消息提取**        |

其中今天最值得阅读的是最后一个文件中的：

```
grpc_deframe_unprocessed_incoming_frames()
```

这个函数与我们课程中的 `LpmDeframer` 解决的是同一个问题。

真实 gRPC 使用 `grpc_slice_buffer` 保存收到的数据切片，检查长度是否足够，满足条件后再提取完整消息，从而减少不必要的内存复制。

------

## 十一、实验验证结果

我已经在你的 WSL Ubuntu 环境中重新编译并运行了今天的课程代码。

| 测试场景                       | 结果   |
| ------------------------------ | ------ |
| 一条消息跨多个 DATA 帧         | ✅ 通过 |
| 多条消息合并、空消息与多流交错 | ✅ 通过 |
| 压缩标记、长度超限与截断检测   | ✅ 通过 |

另外，我还额外测试了不同的分帧大小和输入分块大小，共计 **1408 种组合，全部通过**。

即使每次只给解析器输入 1 字节，它也能正确还原两条订单消息。

这些实验使用课程中的简化协议实现和 Linux `socketpair`，没有编译运行完整的上游 gRPC 库。临时构建产物已清理，仓库代码没有修改。

------

## 十二、本节课总结

今天最需要记住的是下面这张分层图。

```
┌──────────────────────────────────┐
│          C++ 业务对象              │
│          OrderEvent              │
├──────────────────────────────────┤
│          Protobuf                │
│          解决字段如何编码           │
├──────────────────────────────────┤
│          gRPC  5B 消息头           │
│          解决消息如何划分           │
├──────────────────────────────────┤
│          HTTP/2  9B 帧头          │
│          解决帧划分与多路复用        │
├──────────────────────────────────┤
│          TCP                     │
│          提供可靠有序的字节流        │
└──────────────────────────────────┘
```

如果你理解了这四层各自的职责，今天的核心内容就掌握了。

### 最后留给你一道架构思考题

假设现在让你基于 Muduo 自己实现一个简化版 RPC 框架：

- 使用 Protobuf 序列化。
- 使用 4 字节长度前缀解决粘包与拆包。
- 客户端和服务端之间只建立一条 TCP 长连接。

客户端连续发出三个异步请求：

```
GetUserInfo(1001);
GetUserInfo(1002);
GetUserInfo(1003);
```

服务端使用线程池并发处理，由于每个请求耗时不同，响应返回顺序变成：

```
1003 → 1001 → 1002
```

**客户端应该如何知道每一条响应对应的是哪一次函数调用？又应该如何找到对应的回调函数？**

这个问题想明白了，你就能进一步理解 RPC 框架为什么需要请求关联机制，以及 HTTP/2 的 Stream ID 在 gRPC 中发挥了什么作用。
