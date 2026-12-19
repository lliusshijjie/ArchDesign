# NGINX 第七课：可重载反向代理与整周知识复盘

今天进入 NGINX 的最后一节课，[Day 021 · Proxy Lifecycle Lab](D:/my_project/ArchDesign/step2/week-03-nginx/day-021-proxy-lifecycle-lab/README.md)。

最后一课是一个综合性的 C++20 工程实验，将前六节课学习的知识整合到一个真正能够运行的多进程反向代理服务器中。

我已经在你的 WSL Ubuntu 环境下重新编译并运行了该工程，**三个综合测试全部通过，测试结束后没有遗留临时文件。**

这节课我们重点从整体架构、请求生命周期、异常处理三个方面进行总结。

------

# 一、NGINX 整体架构

经过前六节课的学习，现在你应该能够理解下面这张完整的架构图了。

```
                         nginx.conf
                              │
                              ▼
                     ┌────────────────┐
                     │ Master Process │
                     │                │
                     │  配置解析       │
                     │  进程管理       │
                     │  平滑重载       │
                     │  异常回收       │
                     └───────┬────────┘
                             │
                    fork + IPC 通信
                             │
              ┌──────────────┼──────────────┐
              ▼              ▼              ▼
          Worker 1       Worker 2       Worker 3
              │              │              │
              └──────────────┼──────────────┘
                             │
                     共享 Listen Socket
                             │
                           Client
```

我们再进入其中一个 Worker 的内部。

```
                       Worker Process
┌──────────────────────────────────────────────────┐
│                                                  │
│                    epoll_wait                    │
│                         │                        │
│          ┌──────────────┼──────────────┐         │
│          ▼              ▼              ▼         │
│       新连接事件      IO 事件        定时器事件    │
│          │              │                        │
│          └──────┬───────┘                        │
│                 ▼                                │
│            HTTP Request                          │
│                 │                                │
│           Request Pool                           │
│                 │                                │
│                 ▼                                │
│           Phase Engine                           │
│                 │                                │
│          Rewrite / Access                        │
│                 │                                │
│                 ▼                                │
│             Upstream ──────────────────► Backend │
│                 │                                │
│                 ▼                                │
│         Header Filter Chain                      │
│                 │                                │
│                 ▼                                │
│            Event Pipe                            │
│         ┌───────┼────────┐                       │
│         ▼       ▼        ▼                       │
│       内存     临时文件    背压                     │
│         └───────┼────────┘                       │
│                 ▼                                │
│          Body Filter Chain                       │
│                 │                                │
│                 ▼                                │
│            Write Filter ──────────────► Client   │
│                 │                                │
│                 ▼                                │
│            资源统一清理                            │
└──────────────────────────────────────────────────┘
```

这是普通 HTTP 缓冲反向代理的简化架构。

前六节课的知识全部能够在其中找到对应的位置。

------

# 二、前六节课的核心知识汇总

## 2.1 第一课：Master + Worker

**核心思想：进程隔离、职责分离、平滑升级。**

### Master 的职责

- 读取和解析配置文件。
- 创建监听 Socket。
- 创建、管理 Worker 子进程。
- 处理信号。
- 回收异常退出的 Worker。
- 完成配置重载。

### Worker 的职责

- 接收客户端连接。
- 执行事件循环。
- 解析和处理 HTTP 请求。
- 与上游服务器通信。
- 处理缓冲、过滤和响应发送。

### 关键知识点

| 技术            | 作用                           |
| --------------- | ------------------------------ |
| `fork()`        | 创建子进程                     |
| `socketpair()`  | 进程间通信                     |
| `waitpid()`     | 回收子进程                     |
| `SIGHUP`        | 触发配置重载                   |
| `SIGQUIT`       | 优雅退出                       |
| 共享监听 Socket | 多进程接收连接                 |
| Copy-on-Write   | 降低 fork 后的初始内存复制成本 |

### 平滑重载的核心

```
                Master
                   │
             读取新配置
                   │
              校验配置
                   │
           ┌───────┴───────┐
          失败             成功
           │                │
       保留旧配置       创建新 Worker
                            │
                      通知旧 Worker
                            │
                   停止接受新连接
                            │
                   继续处理已有请求
                            │
                      排空后退出
```

当新旧 Worker 同时存在时：

```
旧 Worker（v1） ──────► 继续处理旧请求

新 Worker（v2） ──────► 接管新连接
```

这种设计允许服务在配置更新期间持续运行。

------

## 2.2 第二课：Phase Engine

**核心思想：通过阶段化调度和状态机组织复杂的请求处理流程。**

NGINX 将 HTTP 请求划分为多个处理阶段。

| 阶段           | 主要职责                  |
| -------------- | ------------------------- |
| POST_READ      | 请求读取后的预处理        |
| SERVER_REWRITE | Server 级 URL 重写        |
| FIND_CONFIG    | 查找匹配的 Location       |
| REWRITE        | Location 级 URL 重写      |
| POST_REWRITE   | 判断是否重新匹配 Location |
| PREACCESS      | 限流、连接数限制等        |
| ACCESS         | 权限校验                  |
| POST_ACCESS    | 汇总访问控制结果          |
| PRECONTENT     | 内容生成前的准备          |
| CONTENT        | 静态文件、反向代理等      |
| LOG            | 日志记录                  |

每个阶段可以挂载多个 Handler。

```
REWRITE
    ├── Handler A
    └── Handler B

ACCESS
    ├── Handler C
    └── Handler D

CONTENT
    └── Proxy Handler
```

实际运行时，NGINX 会将注册的处理器组织成便于执行的 Phase Engine 结构，由不同阶段的 Checker 推进执行。

### 最值得掌握的是异步恢复

```
int handler(Request* r)
{
    if (!operationCompleted())
    {
        registerEvent(r);

        return NGX_AGAIN;
    }

    return NGX_OK;
}
```

具体返回值的处理取决于该阶段的 Checker。

```
请求 A 执行
     │
     ├── 等待 IO
     │
     └── 让出执行权

请求 B 执行
请求 C 执行
请求 D 执行

请求 A 的 IO 就绪
     │
     └── 恢复处理
```

Worker 能够同时管理大量连接，关键就在于将等待过程转换成事件和状态。

### 定时器

NGINX 使用红黑树管理大量定时事件，结合距离最近的超时时间控制事件等待。

你之前也提到过小根堆，它同样可以实现定时器管理。红黑树对于任意节点删除和频繁调整定时器也比较方便。

------

## 2.3 第三课：Memory Pool

**核心思想：利用明确的对象生命周期，简化内存分配与资源回收。**

NGINX 中典型的请求内存池：

```
Request Pool
    │
    ├── Block 1
    │    ├── HTTP Header
    │    ├── URI
    │    └── Module Context
    │
    ├── Block 2
    │    ├── Buffer
    │    └── Chain
    │
    ├── Large Allocation List
    │
    └── Cleanup List
```

### 小块内存分配

通过移动指针完成分配。

```
void* allocate(size_t size)
{
    auto* ptr = align(last);

    if (end - ptr >= size)
    {
        last = ptr + size;
        return ptr;
    }

    return allocateNewBlock(size);
}
```

### 大块内存分配

通过独立的内存分配操作获取，并使用链表记录。

### 清理机制

```
请求创建
    ↓
创建内存池
    ↓
不断申请内存
    ↓
注册资源清理回调
    ↓
请求结束
    ↓
执行 Cleanup
    ↓
统一销毁内存池
```

### 与通用内存分配器的区别

| 特性           | NGINX 请求内存池               | jemalloc 等通用分配器 |
| -------------- | ------------------------------ | --------------------- |
| 生命周期       | 明确                           | 不确定                |
| 小对象单独释放 | 通常不支持                     | 支持                  |
| 多线程管理     | 请求池通常由所属执行上下文管理 | 需要考虑              |
| 碎片管理       | 相对简单                       | 复杂                  |
| 分配策略       | 指针递增、分块扩展             | 多级缓存、大小分类等  |
| 回收方式       | 集中回收                       | 分散回收              |

你之前对这一课的理解非常准确。

NGINX 能够使用如此简单的内存分配方式，很重要的原因就是它充分利用了业务场景中的生命周期特征。

------

## 2.4 第四课：Upstream

**核心思想：利用非阻塞 Socket 和状态机完成反向代理。**

一次反向代理请求通常涉及两条连接。

```
Client ◄────────► NGINX ◄────────► Backend
        TCP 连接1         TCP 连接2
```

NGINX 同时扮演服务器和客户端两个角色。

### 核心状态机

```
读取客户端请求
       ↓
连接上游服务器
       ↓
发送上游请求
       ↓
读取上游响应头
       ↓
读取上游响应体
       ↓
发送客户端响应
       ↓
结束
```

### 非阻塞 connect

```
int rc = connect(fd, ...);

if (rc == -1 && errno == EINPROGRESS)
{
    registerWriteEvent(fd);
}
```

收到可写事件后，需要进一步确认连接结果。

```
int error = 0;

getsockopt(
    fd,
    SOL_SOCKET,
    SO_ERROR,
    &error,
    &len
);
```

`EPOLLOUT` 到达并不能直接证明连接成功。

### 重要的异常处理边界

| 故障时机                           | 处理方式                         |
| ---------------------------------- | -------------------------------- |
| 上游连接失败                       | 可以返回 502，或根据策略重试     |
| 上游响应超时                       | 可以返回 504，或根据策略重试     |
| 已收到上游响应头，尚未提交给客户端 | 仍可能有调整响应的机会           |
| 已向客户端提交响应头               | 无法再替换本次响应的 HTTP 状态码 |
| 正文传输中途失败                   | 可能只能截断响应或关闭连接       |

这一课非常重要的知识就是识别操作的**不可逆边界**。

------

## 2.5 第五课：Event Pipe

**核心思想：通过有界缓冲和背压协调生产者与消费者的速度。**

```
        Backend
         100MB/s
            │
            ▼
     ┌─────────────┐
     │  内存缓冲区  │
     └──────┬──────┘
            │
      ┌─────┴─────┐
      ▼           ▼
   临时文件     暂停读取
      │           │
      └─────┬─────┘
            ▼
          Client
          1MB/s
```

还记得你刚刚问我的那段代码吗？

```
while (!canReadMoreUpstream())
{
    writeToDownstream();

    if (done_)
        return;

    if (canReadMoreUpstream())
        break;

    if (!trySpillOneFrontChunk())
    {
        pauseUpstream();
        return;
    }
}
```

它体现了一套非常清晰的资源处理优先级。

1. 优先发送数据，释放内存。
2. 将积压数据转移到临时文件。
3. 暂停读取上游，触发背压。

### FIFO 顺序保证

```
in_flight_out_  ──► 当前尚未发送完成的数据

TempSpillFile   ──► 临时文件中的旧数据

mem_queue_      ──► 内存中的新数据
```

### 磁盘 IO 的异步处理

你之前自己推导出的方案也非常经典。

```
Worker 主线程
      │
      ▼
    任务队列
      │
      ▼
    线程池
      │
   磁盘 IO
      │
      ▼
    完成队列
      │
    eventfd
      │
      ▼
Worker 主线程恢复请求
```

真实 NGINX 支持通过 `aio threads` 和 `aio_write on` 将相应的代理临时文件写入交给线程池处理。

------

## 2.6 第六课：Filter Chain

**核心思想：通过责任链解耦不同的响应处理功能。**

NGINX 维护两条过滤器链。

```
Header Filter Chain

Sub → Gzip → Chunked → Header Filter


Body Filter Chain

Sub → Gzip → Chunked → Write Filter
```

### 函数指针头插法

```
next_filter = top_filter;

top_filter = current_filter;
```

### 注册顺序与执行顺序

```
注册顺序

Write → Chunked → Gzip → Sub

执行顺序

Sub → Gzip → Chunked → Write
```

### 关键协议知识

| 知识点                  | 含义                   |
| ----------------------- | ---------------------- |
| Content-Length          | 正文的确定长度         |
| `content_length_n = -1` | 正文长度未知           |
| Content-Encoding        | 内容编码，例如 gzip    |
| Transfer-Encoding       | 传输编码，例如 chunked |
| `flush`                 | 尽快输出积压的数据     |
| `last_buf`              | 主响应正文结束         |
| `postpone_output`       | 控制小块输出的合并     |

这一课也可以和你之前提出的 `queue<function<void()>>` 联系起来。

任务队列适合保存等待执行的任务，过滤器链适合保存能够被反复使用的处理流程。

------

# 三、最后一课的综合工程

现在进入 [day-021-proxy-lifecycle-lab/code](D:/my_project/ArchDesign/step2/week-03-nginx/day-021-proxy-lifecycle-lab/code)。

这个项目将前六节课的核心机制组织到了同一个反向代理中。

## 3.1 工程目录结构

| 文件                                                         | 职责                             | 对应课程   |
| ------------------------------------------------------------ | -------------------------------- | ---------- |
| [proxy_config.cpp](D:/my_project/ArchDesign/step2/week-03-nginx/day-021-proxy-lifecycle-lab/code/proxy_config.cpp) | 配置解析、合法性校验             | 第一课     |
| [proxy_master.cpp](D:/my_project/ArchDesign/step2/week-03-nginx/day-021-proxy-lifecycle-lab/code/proxy_master.cpp) | 创建 Worker、重载、进程回收      | 第一课     |
| [proxy_worker.cpp](D:/my_project/ArchDesign/step2/week-03-nginx/day-021-proxy-lifecycle-lab/code/proxy_worker.cpp) | epoll 事件循环、连接管理         | 第一、二课 |
| [proxy_session.hpp](D:/my_project/ArchDesign/step2/week-03-nginx/day-021-proxy-lifecycle-lab/code/proxy_session.hpp) | 单连接状态与资源定义             | 第三、四课 |
| [proxy_session.cpp](D:/my_project/ArchDesign/step2/week-03-nginx/day-021-proxy-lifecycle-lab/code/proxy_session.cpp) | 鉴权、上游通信、缓冲、响应头加工 | 第二至六课 |
| [spill_file.cpp](D:/my_project/ArchDesign/step2/week-03-nginx/day-021-proxy-lifecycle-lab/code/spill_file.cpp) | 临时文件生命周期管理             | 第三、五课 |
| [review_upstream.cpp](D:/my_project/ArchDesign/step2/week-03-nginx/day-021-proxy-lifecycle-lab/code/review_upstream.cpp) | 模拟后端服务器                   | 第四课     |
| [review_scenarios.cpp](D:/my_project/ArchDesign/step2/week-03-nginx/day-021-proxy-lifecycle-lab/code/review_scenarios.cpp) | 综合测试与故障注入               | 全部       |

需要说明的是，综合工程采用了教学简化实现。例如第三课的资源管理通过 RAII 和显式清理体现，第六课主要实现响应头注入，没有完整移植此前的内存池、gzip 和 Chunked 模块。

------

# 四、整个项目最重要的数据结构

我建议你重点阅读 [proxy_session.hpp (line 12)](D:/my_project/ArchDesign/step2/week-03-nginx/day-021-proxy-lifecycle-lab/code/proxy_session.hpp#L12)。

其中定义了一个连接状态机。

```
enum class ConnStage {
    kReadClientReq,
    kConnectUpstream,
    kSendUpstreamReq,
    kReadUpstreamHeader,
    kPipeStream,
    kFlushDirectResponse
};
```

以及单个连接对应的上下文对象。

```
struct ProxyConn {
    int client_fd = -1;
    int upstream_fd = -1;

    ConnStage stage = ConnStage::kReadClientReq;

    std::string req_buf;

    std::size_t up_send_off = 0;

    std::string up_hdr_buf;

    bool header_sent = false;
    bool upstream_eof = false;
    bool upstream_paused = false;

    std::string direct_resp;
    std::size_t direct_off = 0;

    std::deque<std::string> body_queue;

    std::string in_flight_out;
    std::size_t in_flight_off = 0;

    std::size_t queue_bytes = 0;

    LazySpillFile spill;
};
```

如果你理解了这个结构体，基本就能够理解整个 Worker 是如何运行的。

| 字段              | 含义                           |
| ----------------- | ------------------------------ |
| `client_fd`       | 客户端连接                     |
| `upstream_fd`     | 后端连接                       |
| `stage`           | 当前执行阶段                   |
| `req_buf`         | 客户端请求数据                 |
| `up_send_off`     | 已向后端发送的请求偏移量       |
| `up_hdr_buf`      | 尚未解析完成的上游响应头       |
| `header_sent`     | 实验中标记响应头已进入输出流程 |
| `upstream_eof`    | 后端数据是否接收完毕           |
| `upstream_paused` | 是否正在对上游施加背压         |
| `body_queue`      | 待发送的数据队列               |
| `in_flight_out`   | 当前正在发送的数据块           |
| `in_flight_off`   | 当前数据块发送进度             |
| `spill`           | 临时文件对象                   |

## 为什么这个结构体如此重要？

因为异步程序必须将执行进度保存起来。

在传统同步代码中：

```
void proxy()
{
    auto request = readRequest();

    connectBackend();

    sendRequest(request);

    auto response = readResponse();

    sendResponse(response);
}
```

执行进度由线程的调用栈、局部变量和程序计数器自然保存。

但是在非阻塞事件驱动模型中，一个函数执行到一半就可能返回。

```
void handleEvent(ProxyConn& conn)
{
    switch (conn.stage)
    {
        case ConnStage::kReadClientReq:
            readRequest(conn);
            break;

        case ConnStage::kConnectUpstream:
            connectBackend(conn);
            break;

        case ConnStage::kPipeStream:
            transferData(conn);
            break;
    }
}
```

下一次事件到达时，再从保存的状态继续执行。

```
连接 A    kReadClientReq
连接 B    kConnectUpstream
连接 C    kPipeStream
连接 D    kReadUpstreamHeader
连接 E    kPipeStream
```

一个 Worker 主线程可以交替推进这些连接。

**从这个角度来看，ProxyConn 相当于程序员手动维护的异步执行上下文。**

这也可以联系到你学习过的 C++20 Coroutine。协程会由编译器生成协程帧，保存挂起点以及跨挂起点存活的局部变量。这里则是开发者显式维护状态机和上下文。

------

# 五、完整追踪一次反向代理请求

假设客户端发送：

```
GET /large HTTP/1.1
Host: localhost
X-Auth-Token: secret-token
```

## 第一步：Worker 接收连接

```
epoll_wait
    ↓
listen_fd 可读
    ↓
accept4()
    ↓
创建 ProxyConn
    ↓
注册 client_fd
```

此时：

```
conn->stage = ConnStage::kReadClientReq;
```

------

## 第二步：读取并校验客户端请求

进入 [handleClientFd() (line 89)](D:/my_project/ArchDesign/step2/week-03-nginx/day-021-proxy-lifecycle-lab/code/proxy_session.cpp#L89)。

校验请求中的 Token。

```
if (extractHeader(conn->req_buf, "X-Auth-Token")
    != cfg_.required_token)
{
    startDirectError(
        conn,
        403,
        "Forbidden",
        "forbidden"
    );

    return;
}
```

这就是第二课 ACCESS 阶段的简化应用。

无权限请求直接返回 `403`，不再访问后端服务器。

------

## 第三步：建立上游连接

进入 [startUpstreamConnect() (line 128)](D:/my_project/ArchDesign/step2/week-03-nginx/day-021-proxy-lifecycle-lab/code/proxy_session.cpp#L128)。

```
socket()
    ↓
非阻塞 connect()
    ↓
等待连接完成
    ↓
getsockopt(SO_ERROR)
    ↓
连接成功 / 502
```

对应第四课。

------

## 第四步：接收并加工上游响应头

进入 [readUpstreamData() (line 225)](D:/my_project/ArchDesign/step2/week-03-nginx/day-021-proxy-lifecycle-lab/code/proxy_session.cpp#L225)。

实验会向上游返回的响应头中注入四个字段。

```
X-Proxy-Gen: 1
X-Config-Version: v1
X-Worker-Pid: 509
X-Filter-Tag: tag-v1
```

这些字段非常有用。

通过客户端收到的响应头，我们可以判断：

- 当前请求由哪一代 Worker 处理。
- 使用的是哪个配置版本。
- 具体的 Worker PID。
- 应用了哪一版响应头处理规则。

这就是第六课 Header Filter 的简化应用，同时也体现了工程中的可观测性设计。

------

## 第五步：转发响应正文

```
读取上游数据
      ↓
内存空间是否充足？
      │
      ├── 是 ──► 加入内存队列
      │
      └── 否 ──► 尝试写入临时文件
                        │
                        └── 无法写入
                              ↓
                          暂停上游
```

对应第五课的缓冲、临时文件和背压机制。

本综合实验使用 16 KiB 的正文缓冲预算处理 512 KiB 的响应数据。

------

## 第六步：清理资源

进入 [removeConn() (line 180)](D:/my_project/ArchDesign/step2/week-03-nginx/day-021-proxy-lifecycle-lab/code/proxy_worker.cpp#L180)。

```
void removeConn(const std::shared_ptr<ProxyConn>& conn)
{
    closeUpstream(conn);

    if (conn->client_fd >= 0)
    {
        epoll_ctl(
            epoll_fd_,
            EPOLL_CTL_DEL,
            conn->client_fd,
            nullptr
        );

        close(conn->client_fd);

        fd_to_conn_.erase(conn->client_fd);

        conn->client_fd = -1;
    }

    conn->spill.cleanup();

    conns_.erase(
        std::remove(conns_.begin(), conns_.end(), conn),
        conns_.end()
    );
}
```

这里集中处理了：

- 上游 Socket 关闭。
- 下游 Socket 关闭。
- epoll 事件移除。
- FD 映射移除。
- 临时文件清理。
- 连接对象引用释放。

无论正常完成还是异常退出，都应该有明确的资源清理路径。

这就是第三课生命周期管理思想的实际应用。

------

# 六、最后一课最重要的三个综合实验

我认为这部分最有工程价值。

因为一个反向代理服务器能够正常转发请求，只是最基本的要求。真正考验架构的是多个异常情况同时发生时，系统还能否维持正常服务。

## 6.1 实验一：慢客户端下载过程中进行 Reload

假设 Worker 1 正在处理一个 512 KiB 的下载请求。

```
Client A
    │
    │ 正在缓慢下载
    ▼
Worker 1
Config v1
    │
    ▼
Backend
```

此时管理员修改配置，并执行 Reload。

```
                 Master
                    │
           ┌────────┴────────┐
           ▼                 ▼
       Worker 1          Worker 2
       Config v1         Config v2
       正在排空           接管新连接
           │                 │
           ▼                 ▼
       Client A          Client B
       慢速下载           正常请求
```

### 本次实际测试结果

| 指标                 | 结果    |
| -------------------- | ------- |
| 旧 Worker PID        | 509     |
| 新 Worker PID        | 510     |
| 两代 Worker 同时存在 | 是      |
| 新请求使用 v2 配置   | 是      |
| 错误 Token 返回 403  | 是      |
| 旧客户端接收字节数   | 524,288 |
| 文件哈希校验         | 通过    |
| 旧 Worker 正常退出   | 是      |
| 遗留临时文件         | 0       |

这说明在当前实验条件下，旧请求能够继续使用旧配置处理，新连接由新 Worker 接管。

这里需要注意，课程通过 `ready_pipe` 和控制消息确认 Worker 的就绪与退出监听状态，这是教学工程自己的同步机制。

真实 NGINX 的重载流程可以参考 [官方进程控制文档](https://nginx.org/en/docs/control.html)。

------

## 6.2 实验二：错误配置与后端宕机

这里需要区分两种完全不同的故障。

### 配置文件本身存在错误

```
worker_processes = 0
```

这是教学工程中的非法配置。

Master 校验失败后：

```
加载新配置
     ↓
校验失败
     ↓
拒绝本次 Reload
     ↓
继续使用旧 Worker
```

### 配置合法，但是后端服务器不可用

例如配置指向一个已经关闭的端口。

```
upstream_port = 12345
```

端口格式完全合法，配置校验可以通过。

但是实际请求到达后：

```
Client
  │
  ▼
Worker
  │
  ▼
connect()
  │
  ▼
连接失败
  │
  ▼
502 Bad Gateway
```

本次实际测试结果：

| 场景                   | 结果          |
| ---------------------- | ------------- |
| 非法配置               | Reload 被拒绝 |
| 原 Worker PID          | 保持不变      |
| 原配置继续服务         | 返回 200      |
| 合法配置指向不可用后端 | Reload 成功   |
| 新 Worker 请求后端失败 | 返回 502      |

这体现了一个非常重要的工程认识。

**配置合法性和运行时服务可用性属于两个不同的验证层面。**

配置文件中的 IP、端口、URL、路径格式全部正确，也无法保证相应服务一定可用。

------

## 6.3 实验三：客户端永久停止读取

假如一个客户端建立连接后，读取完 HTTP 响应头就停止接收数据，同时一直不主动关闭连接。

```
Backend
   │
   ▼
Worker 1
   │
   ×  客户端停止读取
   │
Client
```

此时又发生了 Reload。

```
               Master
                  │
          ┌───────┴───────┐
          ▼               ▼
      Worker 1        Worker 2
      等待旧连接       正常服务
      迟迟无法退出
```

如果没有超时机制，旧 Worker 就可能长时间无法退出。

多次 Reload 后，可能导致多代 Worker 长期共存，持续占用内存、FD 和其他资源。

因此需要设置优雅退出的超时边界。

教学工程中配置：

```
worker_shutdown_timeout_ms = 150
max_temp_file_size = 0
```

本次实际测试结果：

| 指标               | 结果         |
| ------------------ | ------------ |
| 旧 Worker PID      | 517          |
| 新 Worker PID      | 518          |
| 新 Worker 正常服务 | 200 OK       |
| 旧 Worker 等待超时 | 150 ms       |
| 客户端实际接收     | 8,130 字节   |
| 完整响应大小       | 524,288 字节 |
| 客户端观察到 EOF   | 是           |
| 旧 Worker 退出     | 是           |

真实 NGINX 中对应的配置为：

```
worker_shutdown_timeout 30s;
```

这里的 30 秒仅为示例。达到超时时间后，NGINX 会尝试关闭仍然打开的连接，以便 Worker 完成退出。

参考 [worker_shutdown_timeout 官方文档](https://nginx.org/en/docs/ngx_core_module.html#worker_shutdown_timeout)。

这里需要理解，**优雅退出也需要明确的时间上限。**

否则一个异常客户端就可能影响整个服务的升级和资源回收。

------

# 七、NGINX 与 Muduo 的架构对比

学习完第二周 Muduo 和第三周 NGINX 后，我非常建议你将两者放在一起比较。

| 对比项     | Muduo                | NGINX                        |
| ---------- | -------------------- | ---------------------------- |
| 开发语言   | C++                  | C                            |
| 定位       | 网络库               | Web 服务器、反向代理         |
| 并发模型   | 单进程多线程         | 多进程为主                   |
| Reactor    | One Loop Per Thread  | 通常每个 Worker 一个事件循环 |
| 新连接接收 | BaseLoop             | Worker 直接接受连接          |
| IO 处理    | IOLoop               | Worker 主线程                |
| 多核利用   | 多线程               | 多 Worker 进程               |
| 任务通知   | eventfd              | 进程通道、eventfd 等         |
| 定时器     | set + timerfd        | 红黑树 + 事件等待超时        |
| 内存管理   | C++ RAII、智能指针等 | 内存池、Cleanup              |
| 数据缓冲   | Buffer               | ngx_buf_t、ngx_chain_t       |
| 应用层调度 | 回调函数             | Phase Engine                 |
| 数据加工   | 业务自行实现         | Filter Chain                 |
| 故障隔离   | 线程共享进程地址空间 | Worker 进程之间地址空间隔离  |
| 平滑重载   | 需要应用自行设计     | 原生支持                     |
| 文件 IO    | 可自行配合线程池     | 支持线程池及部分异步 IO      |

两者都建立在 Reactor 模型之上，但 NGINX 对一个长期运行的服务器所需要的配置管理、进程生命周期、资源控制和异常恢复做了更加完整的设计。

------

# 八、联系你们 Windows 补丁优化项目

现在再回头看你们项目中的 NGINX 配置。

```
slice 10m;

proxy_cache cache_patch_files;

proxy_cache_key $uri$is_args$args$slice_range;

proxy_set_header Range $slice_range;

proxy_cache_valid 206 30d;

proxy_cache_lock on;
```

你现在应该能够从架构层面理解这些功能分别依赖什么机制。

| 项目功能         | 对应的 NGINX 知识       |
| ---------------- | ----------------------- |
| 配置更新         | Master / Worker Reload  |
| 请求路由         | Location、Phase Engine  |
| 请求鉴权         | Access Phase            |
| CDN 请求转发     | Upstream                |
| CDN 重定向处理   | Upstream、内部跳转      |
| 大补丁下载       | Event Pipe              |
| 慢客户端下载     | Buffering、Backpressure |
| 临时文件管理     | 请求生命周期、Cleanup   |
| Range 范围请求   | Range Filter            |
| 分片下载         | Slice Filter、子请求    |
| 补丁本地缓存     | Proxy Cache             |
| 防止并发重复回源 | Proxy Cache Lock        |

其中缓存管理、Slice 子请求、负载均衡算法等内容，本周课程只涉及了部分基础机制，尚未系统深入它们的源码实现。

这些可以作为你后续进阶学习 NGINX 的方向。

------

# 九、这一周最值得带走的十个架构思想

相比记住具体的 NGINX 函数名，我更希望你掌握以下这些能够迁移到其他工程中的设计思想。

| 架构思想           | NGINX 中的体现          |
| ------------------ | ----------------------- |
| 1. 职责分离        | Master 与 Worker        |
| 2. 故障隔离        | 多进程架构              |
| 3. 多版本共存      | 平滑重载                |
| 4. 事件驱动        | epoll + Reactor         |
| 5. 状态机          | Phase Engine、Upstream  |
| 6. 生命周期管理    | Memory Pool、Cleanup    |
| 7. 资源有界        | Buffer、临时文件额度    |
| 8. 背压机制        | 暂停上游读取            |
| 9. 责任链模式      | Filter Chain            |
| 10. 超时与异常恢复 | Timer、Shutdown Timeout |

这些思想在 Redis、gRPC、Envoy、数据库、消息队列以及你们维护的 Windows 客户端服务中都有应用空间。

------

# 十、最后，如何判断自己是否真正掌握了 NGINX？

我给你列出十个复习问题。如果你能够脱离源码独立回答，说明本周的核心知识已经掌握得比较扎实了。

1. 为什么 NGINX 采用多进程架构，却又允许 Worker 内部使用线程池？
2. 为什么配置重载时需要允许新旧 Worker 同时存在？
3. 单线程 Worker 为什么能够同时处理大量网络连接？
4. 一个异步操作执行到一半返回后，如何保存并恢复执行进度？
5. 为什么 NGINX 可以采用简单的内存池，而 jemalloc 需要复杂的分配和回收策略？
6. 非阻塞 `connect()` 返回 `EINPROGRESS` 后，如何正确判断连接结果？
7. 当 CDN 的数据生产速度远高于客户端消费速度时，如何保证内存不会无限增长？
8. 磁盘 IO 可能阻塞 Worker，如何借助线程池和 eventfd 解决？
9. 为什么响应过滤器需要区分 Header Filter 和 Body Filter？
10. 如果正在进行大文件下载时发生配置重载，同时客户端停止读取，整个系统应该如何完成资源回收？

------

**我对本周 NGINX 课程的一句话总结是：通过多进程实现隔离，通过事件循环管理并发，通过状态机组织异步流程，通过生命周期和背压控制资源，通过过滤器链实现功能扩展。**

如果说第二周的 Muduo 让你理解了一个高性能网络库是如何构建的，那么第三周的 NGINX 就进一步让你理解了，一个高性能网络服务如何在复杂的生产环境中长期、稳定地运行。
