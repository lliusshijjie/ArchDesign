# NGINX 第五课：缓冲、临时文件与慢客户端

今天进入 [Day 019 · Proxy Buffering](D:/my_project/ArchDesign/step2/week-03-nginx/day-019-proxy-buffering/README.md)。

前面四节课，我们已经学习了这些内容。

| 课程       | 核心知识            | 解决的问题                         |
| ---------- | ------------------- | ---------------------------------- |
| 第一课     | Master + Worker     | 如何管理进程、平滑重载             |
| 第二课     | Phase Engine        | 如何组织请求的处理流程             |
| 第三课     | Memory Pool         | 如何高效管理请求生命周期内的内存   |
| 第四课     | Upstream            | 如何异步地与后端服务器通信         |
| **第五课** | **Proxy Buffering** | **如何解决上下游速度不匹配的问题** |

这一课恰好能够回答你上一节课最后提出的问题——大量处于异步等待状态的连接，究竟会不会消耗大量内存？

而且这一课的知识对于你们 Windows 客户端的补丁下载优化功能非常有参考价值。

------

# 一、引入问题

假设我们现在正在下载一个 Windows 补丁。

```
          CDN 服务器
              │
              │ 100 MB/s
              ▼
        ┌───────────┐
        │   NGINX   │
        └───────────┘
              │
              │ 1 MB/s
              ▼
          Client
```

假设补丁大小为 4 GB，按十进制计算。

- CDN 发送整个文件只需要 40 秒。
- 客户端接收整个文件需要 4000 秒。

那么，多出来的数据应该放在哪里？

假设 NGINX 一直按照上游的速度读取数据，忽略网络协议开销。

| 时间 | 已从 CDN 读取 | 已发送给客户端 | 积压数据 |
| ---- | ------------- | -------------- | -------- |
| 1s   | 100 MB        | 1 MB           | 99 MB    |
| 5s   | 500 MB        | 5 MB           | 495 MB   |
| 10s  | 1000 MB       | 10 MB          | 990 MB   |
| 20s  | 2000 MB       | 20 MB          | 1980 MB  |
| 40s  | 4000 MB       | 40 MB          | 3960 MB  |

如果全部保存在内存中，仅仅一个请求就可能积压接近 4 GB 的数据。

假如有 100 个这样的请求呢？

接近 396 GB！

这时候，即使你的 NGINX 采用单线程、非阻塞 IO、epoll，也无法解决这个问题。

**异步 IO 解决了线程等待的问题，但没有解决数据积压的问题。**

这是今天首先需要建立的认识。

------

# 二、假如让你设计这个代理服务器

我们可以考虑三种方案。

## 2.1 方案一：无限制地使用内存

用 C++ 实现一个最简单的生产者消费者模型。

```
std::deque<Buffer> queue;

void onUpstreamReadable()
{
    Buffer buf = recvFromUpstream();

    queue.push_back(std::move(buf));
}

void onDownstreamWritable()
{
    sendToClient(queue.front());

    queue.pop_front();
}
```

这里暂时忽略部分写入等细节。

```
生产者                         消费者
 CDN                           Client
  │                              ▲
  │      ┌─────────────────┐     │
  └─────►│ A B C D E F G H │─────┘
100MB/s  └─────────────────┘   1MB/s
               内存队列
```

生产速度远大于消费速度，队列持续增长。

最终很可能 OOM。

你学习 Muduo 时应该也接触过类似的问题，`TcpConnection` 中的 `outputBuffer_` 同样可能因为对端消费速度过慢而持续增长。

这也是 Muduo 提供 `HighWaterMarkCallback` 的原因之一。

------

## 2.2 方案二：限制内存，暂停上游读取

我们规定每个请求最多使用 32 KiB 的响应体缓冲空间。

```
void onUpstreamReadable()
{
    if (bufferFull())
    {
        disableUpstreamReading();
        return;
    }

    readFromUpstream();
}
```

当内存满了，就暂停读取。

```
       CDN
        │
        │ 暂停读取
        ×
        │
┌─────────────────┐
│ A B C D E F G H │  32 KiB，已满
└─────────────────┘
        │
        ▼
      Client
```

等客户端消费了一部分数据后，再恢复读取。

```
void onDownstreamWritable()
{
    writeToClient();

    if (hasFreeBuffer())
    {
        enableUpstreamReading();
    }
}
```

这个设计解决了内存无限增长的问题。

但是，它又引入了一个问题。

原本 CDN 可能只需要 40 秒便能够完成数据发送，现在可能要维持这条连接接近 4000 秒。

如果上游是一个传统的同步 Web 服务器，那么它可能需要一直占用线程、连接等资源。

这种现象在计算机领域有一个非常重要的名字。

**Backpressure（背压，也叫反压）。**

稍后我们会深入讲解。

------

## 2.3 方案三：内存不足时使用磁盘

既然内存比较昂贵，那么能不能借用磁盘空间？

```
                CDN
                 │
                 ▼
          ┌─────────────┐
          │  内存缓冲区  │
          └─────────────┘
            │         │
       空间不足        │
            ▼         │
      ┌──────────┐    │
      │ 临时文件  │    │
      └──────────┘    │
            │         │
            └────┬────┘
                 ▼
               Client
```

这样，NGINX 可以较快地将 CDN 中的数据接收下来，随后慢慢发送给客户端。

当然，磁盘也不能无限使用。

因此，NGINX 将后两种方案结合起来，并根据当前资源和下游状态决定如何处理。

```
                 收到上游数据
                      │
                      ▼
               内存是否有空间？
                 │         │
                有         无
                 │         │
                 ▼         ▼
             内存缓冲    尝试向下游发送
                           │
                      仍然没有空间
                           │
                           ▼
                    能否写临时文件？
                      │        │
                     能        不能
                      │        │
                      ▼        ▼
                   写入磁盘   暂停读取
                              上游数据
```

这就是今天最核心的设计。

**有界内存缓冲 + 临时文件 + 背压。**

------

# 三、NGINX 如何配置这些缓冲区？

先看一个真实的 NGINX 配置示例。

```
location /download/ {
    proxy_pass http://backend;

    proxy_buffering on;

    proxy_buffer_size 4k;

    proxy_buffers 8 4k;

    proxy_busy_buffers_size 8k;

    proxy_temp_file_write_size 16k;

    proxy_max_temp_file_size 1024m;
}
```

这几个参数非常值得理解。

## 3.1 proxy_buffering

```
proxy_buffering on;
```

开启代理响应缓冲，默认开启。

开启后，NGINX 可以尽可能快地读取上游响应，在内存和临时文件允许的范围内，将上游读取速度与下游发送速度解耦。

注意，开启缓冲也可以边接收边发送，无须等待整个响应接收完成。

------

## 3.2 proxy_buffer_size

```
proxy_buffer_size 4k;
```

用于接收上游响应的第一部分，通常包含 HTTP 响应头。

例如：

```
HTTP/1.1 200 OK
Content-Length: 4294967296
Content-Type: application/octet-stream
Content-Disposition: attachment
```

如果上游响应头过大，超过这个缓冲区，可能会遇到如下错误。

```
upstream sent too big header
```

------

## 3.3 proxy_buffers

```
proxy_buffers 8 4k;
```

表示一个代理请求可以使用 8 个大小为 4 KiB 的缓冲区。

```
┌────┬────┬────┬────┬────┬────┬────┬────┐
│ 4K │ 4K │ 4K │ 4K │ 4K │ 4K │ 4K │ 4K │
└────┴────┴────┴────┴────┴────┴────┴────┘

                 32 KiB
```

这些缓冲区可以按需分配和重复利用。

现在我们可以进一步回答你上一节课提出的内存问题。

假设所有活跃代理请求都使用满这组缓冲区。

| 并发代理请求数 | 仅这组缓冲区占用 |
| -------------- | ---------------- |
| 100            | 3.125 MiB        |
| 1,000          | 31.25 MiB        |
| 10,000         | 312.5 MiB        |
| 100,000        | 约 3.05 GiB      |

而且还没有计算以下资源。

- 请求内存池
- HTTP 请求头与响应头
- 上下游连接对象
- TCP 内核收发缓冲区
- SSL/TLS 相关内存
- 其他模块的上下文

所以你之前的判断是正确的。

**高并发情况下，NGINX 仍然可能消耗大量内存。它的优势在于能够控制每个请求的资源开销。**

------

## 3.4 proxy_busy_buffers_size

```
proxy_busy_buffers_size 8k;
```

这个参数稍微有点难理解。

假设现在有 8 个缓冲区，每个 4 KiB。

```
┌────┬────┬────┬────┬────┬────┬────┬────┐
│ A  │ B  │ C  │ D  │ E  │ F  │ G  │ H  │
└────┴────┴────┴────┴────┴────┴────┴────┘
 └───────┘ └────────────────────────────┘
  正在发送        其余缓冲区
    8 KiB
```

在上游响应还没有完全读取完毕时，该参数限制正在向客户端发送的 busy 缓冲区总大小。

其余缓冲区可以继续参与上游读取、临时文件写入等操作。

这里的 8 KiB 属于已有缓冲区的使用限制，无须额外再加 8 KiB。

------

## 3.5 proxy_max_temp_file_size

```
proxy_max_temp_file_size 1024m;
```

限制普通代理响应可以使用的临时文件大小，默认值为 1024 MiB。

如果设置为：

```
proxy_max_temp_file_size 0;
```

就禁止普通代理响应溢写到临时文件。

此时内存缓冲耗尽，下游又无法继续接收数据，就需要向上游施加背压。

另外，`proxy_temp_file_write_size` 用于限制单次向临时文件写入的数据量。

有一个与你们补丁项目特别相关的细节，**`proxy_max_temp_file_size` 的限制不适用于需要缓存到磁盘或通过 `proxy_store` 存储的响应。**

以上配置可以对照 [NGINX 官方 proxy 模块文档](https://nginx.org/en/docs/http/ngx_http_proxy_module.html)。

------

# 四、NGINX 源码中如何实现？

这一节我们开始进入源码。

NGINX 中负责这套缓冲机制的核心结构叫作：

```
ngx_event_pipe_t
```

源码位置：

- [ngx_event_pipe.h](https://github.com/nginx/nginx/blob/release-1.28.0/src/event/ngx_event_pipe.h)
- [ngx_event_pipe.c](https://github.com/nginx/nginx/blob/release-1.28.0/src/event/ngx_event_pipe.c)
- [ngx_http_upstream.c](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_upstream.c)

这里的 `pipe` 表示数据传输管道的抽象，与第一课中讲解 IPC 时涉及的操作系统管道是两个概念。

## 4.1 核心数据结构

我们将真实结构体简化一下，只保留当前需要关注的字段。

```
struct EventPipe
{
    Connection* upstream;
    Connection* downstream;

    Chain* free_raw_bufs;

    Chain* in;
    Chain* out;
    Chain* busy;
    Chain* free;

    BufferConfig bufs;

    size_t busy_size;

    TempFile* temp_file;
    size_t max_temp_file_size;

    bool upstream_blocked;
    bool upstream_eof;
};
```

其中最重要的是几条链表。

| 字段            | 作用                                       |
| --------------- | ------------------------------------------ |
| `upstream`      | 与后端服务器建立的连接                     |
| `downstream`    | 与客户端建立的连接                         |
| `free_raw_bufs` | 可以重新用于接收上游数据的原始缓冲区       |
| `in`            | 已经接收、等待处理或输出的数据             |
| `out`           | 等待输出的数据链，可以引用临时文件中的数据 |
| `busy`          | 已交给输出过滤器、尚未完全消费的数据       |
| `free`          | 可以复用的链节点及相关缓冲结构             |
| `temp_file`     | 临时文件                                   |
| `upstream_eof`  | 上游是否已经读完                           |

你可以看出，NGINX 大量使用链表来管理缓冲区。

------

## 4.2 为什么使用链表？

假如让我们用 C++ 实现，可能会想到：

```
std::vector<char> buffer;
```

当不断接收数据时：

```
buffer.insert(
    buffer.end(),
    data,
    data + len
);
```

如果空间不足，可能发生扩容和数据搬运。

而且当队头的数据已经发送完毕时，直接删除前面的数据也可能产生移动开销。

NGINX 使用类似下面的结构。

```
struct Buffer
{
    char* start;
    char* end;

    char* pos;
    char* last;
};

struct Chain
{
    Buffer* buf;

    Chain* next;
};
```

形成：

```
 Chain A       Chain B       Chain C
┌────────┐    ┌────────┐    ┌────────┐
│  buf   │───►│  buf   │───►│  buf   │──► NULL
└───┬────┘    └───┬────┘    └───┬────┘
    │             │             │
    ▼             ▼             ▼
┌────────┐    ┌────────┐    ┌────────┐
│  4 KiB │    │  4 KiB │    │  4 KiB │
└────────┘    └────────┘    └────────┘
```

在不同处理阶段，可以通过改变链表之间的关系、移动指针来管理数据。

一个缓冲区发送完成后，可以重新拿来接收新数据。

这就和第三课讲解的内存池联系起来了。

**内存池负责申请与统一释放内存，缓冲区链表负责在请求生命周期内反复利用这些内存。**

这两个机制结合起来，就可以避免处理大文件期间不断地申请内存。

------

# 五、缓冲区内的四个指针

这是 NGINX 源码中非常经典的设计，你以后阅读其他网络框架也经常能看到。

```
struct Buffer
{
    char* start;
    char* pos;
    char* last;
    char* end;
};
```

假设现在申请了一个 4096 字节的缓冲区。

## 第一步：刚申请完成

```
start
pos
last                                  end
  ↓                                    ↓
  ┌────────────────────────────────────┐
  │              空闲空间               │
  └────────────────────────────────────┘
```

## 第二步：从上游读取了 3000 字节

```
start
pos                         last       end
  ↓                           ↓         ↓
  ┌───────────────────────────┬─────────┐
  │        有效数据            │ 空闲空间 │
  └───────────────────────────┴─────────┘
            3000 B              1096 B
```

此时：

```
last += 3000;
```

## 第三步：向客户端发送了 1000 字节

```
start       pos              last       end
  ↓          ↓                 ↓         ↓
  ┌──────────┬─────────────────┬─────────┐
  │ 已发送    │    待发送数据    │ 空闲空间 │
  └──────────┴─────────────────┴─────────┘
     1000 B         2000 B        1096 B
```

此时只需要：

```
pos += 1000;
```

整个过程不需要移动剩余的 2000 字节。

通过指针相减，便可以获得当前状态。

```
// 缓冲区总容量
capacity = end - start;

// 当前待发送的数据量
readable = last - pos;

// 尾部剩余可写空间
writable = end - last;
```

## 第四步：所有数据发送完毕

```
if (pos == last)
{
    pos = start;
    last = start;
}
```

在确认没有其他使用者引用这些数据之后，缓冲区就可以重新使用。

这个设计是不是很熟悉？

Muduo 中 `Buffer` 的设计与其非常相似。

| NGINX        | Muduo                      |
| ------------ | -------------------------- |
| `start`      | `begin()`                  |
| `pos`        | `readerIndex_` 对应的位置  |
| `last`       | `writerIndex_` 对应的位置  |
| `end`        | `begin() + buffer_.size()` |
| `last - pos` | `readableBytes()`          |
| `end - last` | `writableBytes()`          |

Muduo 使用下标，NGINX 使用指针，两者的基本思想一致。

------

# 六、NGINX 如何实现背压？

**这是我认为本节课最重要的知识点。**

我们在第二课已经学习过，Worker 通过 epoll 监听网络事件。

对于一个反向代理请求，实际上存在两条连接。

```
  Client                NGINX                 Backend
     │                    │                      │
     │◄──── TCP 连接1 ────►│◄──── TCP 连接2 ─────►│
     │                    │                      │
                   downstream_fd           upstream_fd
```

从响应数据传输的角度看，NGINX 主要关注两个事件。

| 事件                       | 含义                     |
| -------------------------- | ------------------------ |
| `upstream_fd + EPOLLIN`    | 后端有数据可以读取       |
| `downstream_fd + EPOLLOUT` | 可以尝试向客户端发送数据 |

假设现在客户端消费速度非常慢。

## 6.1 第一步：下游发送缓冲区满了

Worker 调用：

```
ssize_t n = send(
    downstream_fd,
    data,
    len,
    0
);
```

返回：

```
n == -1
errno == EAGAIN
```

说明当前下游 Socket 发送缓冲区没有足够的可用空间。

此时 Worker 保存发送进度，等待后续可写事件。

Worker 仍然可以继续处理其他连接。

------

## 6.2 第二步：用户态缓冲区逐渐耗尽

```
      Backend
         │
         ▼
┌─────────────────────┐
│ A B C D E F G H     │  用户态缓冲区已满
└─────────────────────┘
         │
         ▼
┌─────────────────────┐
│ Socket Send Buffer  │  内核发送缓冲区已满
└─────────────────────┘
         │
         ▼
      Client
```

如果此时临时文件也无法继续写入，NGINX 就需要暂停读取上游。

我们课程中的 C++ 实验采用以下方式。

```
epollOp(
    EPOLL_CTL_MOD,
    upstream_fd_,
    EPOLLRDHUP
);
```

原本监听：

```
EPOLLIN | EPOLLRDHUP
```

现在只保留：

```
EPOLLRDHUP
```

暂时取消对上游可读事件的关注。

真实 NGINX 的事件管理更加复杂，主要通过缓冲区状态和事件处理流程控制是否继续读取，不一定每次直接摘除 `EPOLLIN`。

------

## 6.3 第三步：NGINX 不读取，上游为什么就会变慢？

你可能会有这样的疑问。

> NGINX 只是不调用 recv 了，CDN 怎么知道自己应该减慢发送速度？

这就涉及 TCP 的流量控制机制了。

```
        CDN
         │
         │ 持续发送
         ▼
┌──────────────────────┐
│ NGINX 内核接收缓冲区  │
└──────────────────────┘
         │
         │ recv() 已暂停
         ×
         │
      NGINX Worker
```

当 NGINX 不再调用 `recv()` 时，上游连接对应的内核接收缓冲区会逐渐被填满。

TCP 接收方通告给发送方的接收窗口 `rwnd` 也会逐渐减小。

```
rwnd = 64 KiB
       ↓
rwnd = 32 KiB
       ↓
rwnd = 16 KiB
       ↓
rwnd = 0
```

这里是简化示意。

当接收窗口变成零时，发送方将暂停正常的数据发送，并保留窗口探测等机制。

继续积压后，CDN 自己的发送缓冲区也可能被填满。

如果 CDN 使用非阻塞 Socket，那么它的 `send()` 同样可能返回 `EAGAIN`。

整个压力传递过程如下。

```
客户端消费慢
      ↓
NGINX 下游发送缓冲区满
      ↓
NGINX 用户态缓冲区满
      ↓
NGINX 暂停读取上游
      ↓
NGINX 上游接收缓冲区满
      ↓
TCP 接收窗口缩小
      ↓
CDN 发送速度下降
```

**这就是背压从消费者向生产者传递的完整过程。**

其中，NGINX 的应用层缓冲策略与 TCP 的流量控制机制共同发挥作用。

参考 [RFC 9293 · TCP](https://www.rfc-editor.org/rfc/rfc9293.html)。

------

## 6.4 第四步：恢复读取

当客户端重新开始消费数据后：

```
客户端读取数据
      ↓
下游 Socket 恢复可写
      ↓
EPOLLOUT
      ↓
Worker 发送积压数据
      ↓
用户态缓冲区重新出现空间
      ↓
恢复上游读取
```

课程实验对应的代码：

```
void maybeResumeUpstream()
{
    if (upstream_paused_ && !upstream_eof_)
    {
        if (canReadMoreUpstream())
        {
            upstream_paused_ = false;

            epollOp(
                EPOLL_CTL_MOD,
                upstream_fd_,
                EPOLLIN | EPOLLRDHUP
            );
        }
    }
}
```

源码位置：[event_pipe.cpp 第 286 行附近 (line 286)](D:/my_project/ArchDesign/step2/week-03-nginx/day-019-proxy-buffering/code/event_pipe.cpp#L286)。

这个机制在很多软件中都能见到，例如消息队列、线程池、数据库连接池和网络框架。

本质上都是通过限制资源的使用，使得生产者感知消费者的处理能力。

------

# 七、临时文件如何保证数据顺序？

这里有一个非常有意思的算法设计。

假设上游按照顺序发送了 8 个数据块。

```
A → B → C → D → E → F → G → H
```

我们的内存缓冲区只能容纳 4 个数据块。

假设客户端此时暂时无法接收数据。

## 7.1 收到前四个数据块

```
内存队列

┌───┬───┬───┬───┐
│ A │ B │ C │ D │
└───┴───┴───┴───┘

临时文件

空
```

此时内存已满。

------

## 7.2 即将接收 E

我们可以把最老的数据 A 写入临时文件。

```
临时文件
┌───┐
│ A │
└───┘

内存队列
┌───┬───┬───┬───┐
│ B │ C │ D │ E │
└───┴───┴───┴───┘
```

------

## 7.3 继续接收 F、G、H

最终可以形成下面的逻辑布局。

```
临时文件
┌───┬───┬───┬───┐
│ A │ B │ C │ D │
└───┴───┴───┴───┘

内存队列
┌───┬───┬───┬───┐
│ E │ F │ G │ H │
└───┴───┴───┴───┘
```

那么恢复发送时，就非常简单了。

```
先发送临时文件中的数据

A → B → C → D

再发送内存中的数据

E → F → G → H
```

注意，这里为了说明顺序，暂时省略了课程代码中为磁盘回读预留的缓冲区。

这种设计维护了一个非常重要的不变量。

**临时文件中尚未发送的数据，永远早于内存队列中的数据。**

因此，无须给每个块维护复杂的全局顺序索引。

这也是为什么课程代码选择：

```
mem_queue_.front();
```

将最老的数据写入临时文件。

------

## 7.4 如果一个数据块只发送了一半呢？

假设 A 的大小为 4096 字节。

但是调用 `send()` 时只成功发送了 1000 字节。

```
A
┌──────────┬──────────────────────┐
│ 已发送    │       尚未发送        │
└──────────┴──────────────────────┘
   1000 B           3096 B
```

此时绝对不能开始发送 B。

因此，课程代码中额外维护了两个变量。

```
std::vector<char> in_flight_out_;

std::size_t in_flight_off_;
```

分别保存当前正在发送的数据块，以及已发送的偏移量。

最终的发送优先级如下。

```
第一优先级
in_flight_out_
当前尚未发送完毕的数据块
          │
          ▼
第二优先级
TempSpillFile
临时文件中尚未读取的数据
          │
          ▼
第三优先级
mem_queue_
内存队列中的新数据
```

对应源码：[loadNextOutChunk() (line 220)](D:/my_project/ArchDesign/step2/week-03-nginx/day-019-proxy-buffering/code/event_pipe.cpp#L220)。

这是课程 C++ 模型保证 FIFO 的核心。

真实 NGINX 则利用 `ngx_chain_t`、`ngx_buf_t` 以及文件偏移量等组织待发送数据，能够直接让缓冲区描述文件中的某一段数据，不局限于课程中的 `pread()` 回读方式。

------

# 八、阅读我们第五课的实验代码

现在进入本地工程。

[day-019-proxy-buffering/code](D:/my_project/ArchDesign/step2/week-03-nginx/day-019-proxy-buffering/code)

推荐按照下面的顺序阅读。

| 文件                                                         | 作用                       |
| ------------------------------------------------------------ | -------------------------- |
| [event_pipe.hpp](D:/my_project/ArchDesign/step2/week-03-nginx/day-019-proxy-buffering/code/event_pipe.hpp) | 缓冲配置和统计信息         |
| [event_pipe.cpp](D:/my_project/ArchDesign/step2/week-03-nginx/day-019-proxy-buffering/code/event_pipe.cpp) | 核心事件循环、缓冲区、背压 |
| [temp_spill_file.hpp](D:/my_project/ArchDesign/step2/week-03-nginx/day-019-proxy-buffering/code/temp_spill_file.hpp) | 临时文件抽象               |
| [temp_spill_file.cpp](D:/my_project/ArchDesign/step2/week-03-nginx/day-019-proxy-buffering/code/temp_spill_file.cpp) | 临时文件读写与清理         |
| [buffering_scenarios.cpp](D:/my_project/ArchDesign/step2/week-03-nginx/day-019-proxy-buffering/code/buffering_scenarios.cpp) | 三种测试场景               |

## 8.1 配置结构

```
struct PipeConfig {
    std::size_t buf_size = 4096;
    std::size_t max_mem_buffers = 4;
    std::size_t max_temp_file_size = 512 * 1024;
};
```

这里设置了三个限制。

```
单个缓冲区大小      4 KiB

最大缓冲区数量      4

内存缓冲预算        16 KiB

临时文件上限        512 KiB
```

------

## 8.2 Event Loop 的执行顺序

重点阅读 [event_pipe.cpp 第 68 行附近 (line 68)](D:/my_project/ArchDesign/step2/week-03-nginx/day-019-proxy-buffering/code/event_pipe.cpp#L68)。

我将其简化为下面的代码。

```
while (!done_)
{
    auto events = epoll_wait(...);

    // 1. 优先处理下游写事件
    for (auto& event : events)
    {
        if (isDownstreamWritable(event))
        {
            writeToDownstream();
        }
    }

    // 2. 处理上游读事件
    for (auto& event : events)
    {
        if (isUpstreamReadable(event))
        {
            readFromUpstream();
        }
    }

    // 3. 尝试发送刚收到的数据
    writeToDownstream();

    // 4. 检查是否可以恢复读取
    maybeResumeUpstream();

    // 5. 更新 EPOLLOUT 监听状态
    syncDownstreamWriteInterest();

    // 6. 判断请求是否完成
    checkCompletion();
}
```

这里有一个值得思考的细节。

**为什么优先处理下游写事件？**

假设当前内存已经占用了 16 KiB，恰好达到上限，同时收到两个事件。

```
upstream_fd    EPOLLIN
downstream_fd  EPOLLOUT
```

如果先读取上游：

```
发现内存已满
     ↓
写入临时文件 4 KiB
     ↓
读取新数据 4 KiB
     ↓
发送下游数据
```

如果先处理下游：

```
发送下游数据 4 KiB
     ↓
腾出 4 KiB 内存
     ↓
读取新数据 4 KiB
```

第二种顺序可能直接避免一次磁盘写入。

真实 NGINX 的 `ngx_event_pipe()` 同样会在 `do_write` 成立时优先尝试向下游输出数据。

这个处理顺序本身就是一种优化。

------

## 8.3 内存不足时的处理

重点阅读 [readFromUpstream() (line 179)](D:/my_project/ArchDesign/step2/week-03-nginx/day-019-proxy-buffering/code/event_pipe.cpp#L179)。

```
while (!canReadMoreUpstream())
{
    if (!trySpillOneFrontChunk())
    {
        upstream_paused_ = true;

        ++upstream_pauses_;

        epollOp(
            EPOLL_CTL_MOD,
            upstream_fd_,
            EPOLLRDHUP
        );

        return;
    }
}
```

逻辑非常清晰。

```
还有内存空间吗？
       │
       否
       ▼
尝试将最老的数据写入临时文件
       │
  ┌────┴────┐
 成功       失败
  │          │
  ▼          ▼
重新检查    暂停读取上游
内存空间
```

这几行代码就是本节课的核心实现之一。

------

## 8.4 为什么要预留一个缓冲区？

课程中还有一个很巧妙的函数。

```
std::size_t maxQueueBytesAllowed() const
{
    if (spill_file_.unreadBytes() > 0)
    {
        return max_mem_bytes_ - cfg_.buf_size;
    }

    return max_mem_bytes_;
}
```

假设我们只有 16 KiB 内存预算。

现在磁盘中还有未发送的数据。

```
磁盘
[A][B][C][D]

内存
[E][F][G][H]
```

按照 FIFO 规则，下一个应该发送的是 A。

但是需要先将 A 从磁盘中读取到内存。

此时内存已经满了，该怎么办？

如果再申请一个 4 KiB 的缓冲区，内存使用便会变成 20 KiB，超过既定预算。

因此，课程模型提前预留一个缓冲区。

```
磁盘
[A][B][C][D]

内存
[E][F][G][预留]
```

当需要发送 A 时：

```
内存
[E][F][G][A]
```

A 发送完毕，再复用这个位置读取 B。

这样即使磁盘中存在大量积压数据，课程模型统计的有效缓冲数据也能控制在 16 KiB 以内。

这属于非常典型的资源预留设计。

------

# 九、实际运行实验

我刚刚在你的 WSL Ubuntu 环境下重新编译并运行了第五课的代码，还额外执行了讲义中的进阶实验。

整个实验使用：

- C++20
- Linux epoll
- 两组 `AF_UNIX socketpair`
- 一个模拟上游的生产者线程
- 一个模拟客户端的消费者线程
- 一个执行 EventPipe 的事件循环
- 256 KiB 固定响应数据
- FNV-1a 64 位哈希校验

这里使用真实的非阻塞 Socket 来模拟上下游，TCP 窗口变化属于前面讲解的实际网络环境机制。

## 9.1 慢客户端对比实验

保持内存预算为 16 KiB，改变临时文件大小。

下面是本次额外对照实验的实际结果。

| 指标             | 允许 512 KiB 临时文件 | 允许 64 KiB 临时文件 | 禁止临时文件 |
| ---------------- | --------------------- | -------------------- | ------------ |
| 响应数据         | 256 KiB               | 256 KiB              | 256 KiB      |
| 缓冲数据峰值     | 16,384 B              | 16,384 B             | 16,128 B     |
| 临时文件写入量   | 241,920 B             | 64,448 B             | 0 B          |
| 上游暂停次数     | 0                     | 22                   | 29           |
| 上游读取完成时间 | 2.94 ms               | 143.99 ms            | 132.53 ms    |
| 下游写入完成时间 | 183.22 ms             | 148.77 ms            | 141.54 ms    |
| 数据校验         | 通过                  | 通过                 | 通过         |

实验时间会受到线程调度影响，重点观察上下游完成时间的差距和暂停次数。

### 场景一：允许充分使用临时文件

```
上游  █  2.94ms

下游  ███████████████████████████████  183.22ms
```

上游的全部数据在约 3 ms 时已经被代理读取完成。

剩下的时间，代理独自负责向慢客户端发送数据。

上游连接可以提前释放。

### 场景二：只允许使用 64 KiB 临时文件

```
上游  ████████████████████████  143.99ms

下游  █████████████████████████ 148.77ms
```

代理先使用临时文件缓冲一部分数据。

当剩余磁盘额度容纳不下下一个完整数据块后，开始向上游施加背压。

期间暂停了 22 次上游读取。

这也验证了临时文件和背压能够同时发挥作用。

### 场景三：禁止使用临时文件

```
上游  ██████████████████████   132.53ms

下游  ████████████████████████ 141.54ms
```

由于只有 16 KiB 内存缓冲，上游与下游的完成时间非常接近。

客户端的消费速度直接影响了代理读取上游的速度。

**允许临时文件的主要收益是提前释放上游资源，并不能突破客户端自身的下载速度限制。**

另外，实验中的内存峰值只统计内存队列和当前发送块的有效数据，不能直接等同于整个进程的 RSS。

## 9.2 实验中发现的一个问题

本次运行还发现课程代码中有一个值得注意的问题。

原有三个 CTest 测试中，两个慢客户端测试通过，快速客户端测试未通过。

快速客户端测试预期全程不产生临时文件，但我额外重复运行了 30 次快速客户端场景。

- 19 次没有产生临时文件。
- 11 次产生了临时文件。
- 30 次数据校验和内存预算检查均正常。

原因在于，即使消费者没有主动休眠，线程调度也可能让生产者短时间内快于消费者。而当前教学代码会在一次上游读取循环中持续读取，直到遇到 `EAGAIN` 或资源限制。

因此，快速客户端也可能出现短暂的数据积压。

这说明课程中“快客户端一定零落盘”的测试假设过于严格。本次只进行了实验验证，没有修改你的仓库代码。

------

# 十、proxy_buffering off 与禁止临时文件的区别

这也是实际项目中非常容易混淆的两个配置。

## 配置一

```
proxy_buffering on;

proxy_buffers 8 4k;

proxy_max_temp_file_size 0;
```

仍然允许使用多块内存缓冲区。

```
Backend
   │
   ▼
[A][B][C][D][E][F][G][H]
   │
   ▼
Client
```

普通代理响应不能溢写到临时文件。

------

## 配置二

```
proxy_buffering off;
```

NGINX 会尽快地将收到的数据传递给客户端，使用规模较小的接收缓冲来完成传输。

```
Backend
   │
   ▼
[Buffer]
   │
   ▼
Client
```

这种模式更加适合强调实时性的流式响应。

例如：

- ChatGPT 逐字返回的 SSE 响应
- 实时日志推送
- 流式接口
- 实时进度通知

假如一个 AI 服务每隔几十毫秒生成一小段文本，代理缓冲可能导致这些内容积累到一定程度才一起到达客户端。

此时关闭响应缓冲通常更合适。

| 对比项             | 开启缓冲并允许临时文件 | 开启缓冲并禁止临时文件 | 关闭缓冲             |
| ------------------ | ---------------------- | ---------------------- | -------------------- |
| 多块内存缓冲       | 支持                   | 支持                   | 不走常规多块缓冲路径 |
| 普通响应临时文件   | 支持                   | 禁止                   | 不使用               |
| 上下游速度解耦能力 | 较强                   | 有限                   | 较弱                 |
| 流式响应实时性     | 取决于缓冲与刷新       | 取决于缓冲与刷新       | 通常较好             |
| 常见场景           | 大响应、普通代理       | 限制磁盘 IO            | SSE、实时推送        |

------

# 十一、联系你们 Windows 补丁优化项目

我又核对了一下你们 BASE 仓库中现有的 `upstream/V90_SP3_PATCH2_HUALI_HOTFIX` 分支配置。当前本地没有找到完全同名的 `upstream/V90_SP3_PATCH2_HUALI` 引用。

对应文件是 [nginx.conf (line 127)](D:/work/TRUSTONE_PUBLIC/ATOM_REPO/TRUSTONE_BASE/aisgltx/nginx/conf/nginx.conf#L127)。

你们的补丁下载代理中存在以下配置。

```
location /client_mananger/patch/patch_files/ {
    slice             10m;

    proxy_cache       cache_patch_files;

    proxy_cache_key   $uri$is_args$args$slice_range;

    proxy_set_header  Range $slice_range;

    proxy_cache_valid 206 30d;

    proxy_cache_lock  on;

    proxy_cache_lock_timeout 5m;
}
```

现在你应该能够进一步理解这个设计。

这里涉及三个不同层次的机制。

## 11.1 Buffering —— 解决传输速度差异

```
CDN
 │
 ▼
NGINX 内存缓冲
 │
 ▼
补丁下载客户端
```

负责解决 CDN 和客户端下载速度不一致的问题。

## 11.2 Slice —— 解决大文件分片问题

```
slice 10m;
```

假设有一个 100 MiB 的补丁。

```
┌────┬────┬────┬────┬────┬────┬────┬────┬────┬────┐
│ 10 │ 10 │ 10 │ 10 │ 10 │ 10 │ 10 │ 10 │ 10 │ 10 │
└────┴────┴────┴────┴────┴────┴────┴────┴────┴────┘
                       MiB
```

NGINX 可以通过 HTTP Range 请求分片获取数据，并对各个分片分别缓存。

这里的 `10m` 表示分片大小，并不意味着每个请求必须申请 10 MiB 内存。

具体机制可以参考 [NGINX Slice 模块](https://nginx.org/en/docs/http/ngx_http_slice_module.html)。

## 11.3 Cache —— 解决重复下载问题

```
proxy_cache cache_patch_files;

proxy_cache_valid 206 30d;
```

如果之前已经成功缓存了某个补丁分片，后续符合条件的请求便可以直接使用缓存。

```
第一次下载

Client ──► NGINX ──► CDN
              │
              ▼
           本地缓存


再次下载且缓存命中

Client ──► NGINX
              │
              ▼
           本地缓存
```

这里尤其要区分临时文件与缓存文件。

| 对比项             | 临时文件 Temp File         | 缓存文件 Cache         |
| ------------------ | -------------------------- | ---------------------- |
| 主要目的           | 解决上下游速度差异         | 避免重复获取数据       |
| 生命周期           | 通常随当前请求结束而清理   | 可以跨请求长期存在     |
| 能否被其他请求复用 | 通常不能                   | 可以                   |
| 主要配置           | `proxy_max_temp_file_size` | `proxy_cache`          |
| 典型应用           | 慢客户端下载               | 补丁、安装包、静态资源 |

你们实际使用了分片缓存，因此开头那个 4 GB 文件一次性从 CDN 读取的例子属于简化模型，实际补丁下载还会受到分片请求和缓存命中情况的影响。

------

# 十二、总结

我们可以把前几节课的知识串联到一起。

```
                 Master
                    │
                    ▼
                 Worker
                    │
                    ▼
                Event Loop
                    │
                    ▼
              HTTP Phase Engine
                    │
             Request Memory Pool
                    │
                    ▼
                 Upstream
                    │
                    ▼
              ngx_event_pipe
                    │
          ┌─────────┼─────────┐
          ▼         ▼         ▼
       内存缓冲   临时文件     背压
          │         │         │
          └─────────┼─────────┘
                    ▼
                  Client
```

第五课希望你真正掌握以下五个知识点。

1. **异步 IO 解决线程等待问题，有界缓冲解决数据积压问题。**
2. **通过缓冲区复用，降低频繁申请和释放内存的开销。**
3. **通过临时文件，利用磁盘空间换取上游资源的提前释放。**
4. **通过背压机制，让生产者感知消费者的处理能力。**
5. **通过 FIFO 不变量，保证内存与磁盘交替存储时的数据顺序。**

其中第四点尤其值得掌握，它是你以后学习 Kafka、Redis、RPC 框架以及各种高并发系统时都会遇到的设计思想。

------

最后，留给你一个我认为非常值得思考的问题。

前面几节课我们一直在强调，NGINX Worker 通常使用单线程事件循环，任何耗时的阻塞操作都可能影响整个 Worker 上的其他连接。

但是今天我们又引入了磁盘临时文件。

```
pwrite(fd, buffer, size, offset);

pread(fd, buffer, size, offset);
```

**磁盘 IO 本身也可能阻塞，尤其是在磁盘负载非常高的时候。那么 NGINX 将数据写入临时文件，岂不是又有可能阻塞整个 Worker？**

即使给普通磁盘文件设置 `O_NONBLOCK`，它能够像非阻塞 Socket 一样配合 epoll 工作吗？

这个问题非常值得你结合前面学习的 Reactor 模型思考一下。