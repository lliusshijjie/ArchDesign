# Day 018 · NGINX Upstream 连接与代理状态机

今天进入 [NGINX 第四课：Upstream 连接和代理状态机](D:/my_project/ArchDesign/step2/week-03-nginx/day-018-upstream-proxy/README.md)。

前三节课我们已经分别学习了：

| 课程        | 核心知识点                                 |
| ----------- | ------------------------------------------ |
| Day 015     | Master-Worker、进程管理、平滑重载          |
| Day 016     | HTTP Phase、异步挂起与恢复                 |
| Day 017     | 请求内存池、资源生命周期管理               |
| **Day 018** | **反向代理、非阻塞连接、状态机、故障转移** |

今天终于来到了 NGINX 最核心的业务功能之一——**反向代理**。

还记得你刚开始学习 NGINX 时说的那句话吗？

> 我理解的是将客户端的请求转到服务端的某个接口上。

今天我们就从源码层面研究这个转发过程究竟是如何实现的。

------

# 一、什么是 Upstream？

假设现在有如下架构。

```
客户端                NGINX               后端服务器
  │                     │                     │
  │──── HTTP 请求 ─────►│                     │
  │                     │──── HTTP 请求 ─────►│
  │                     │                     │
  │                     │◄─── HTTP 响应 ──────│
  │◄──── HTTP 响应 ─────│                     │
```

在 NGINX 的视角下，有两个非常重要的概念。

| 概念               | 含义                       |
| ------------------ | -------------------------- |
| Downstream（下游） | 向 NGINX 发起请求的客户端  |
| Upstream（上游）   | NGINX 向其请求资源的服务器 |

```
      Downstream                 Upstream
           │                         │
           ▼                         ▼
客户端 ◄────────────► NGINX ◄────────────► 后端服务
                       │
                同时扮演两种角色
                 Server + Client
```

这意味着，在典型的 HTTP/1.1 反向代理场景中，NGINX 需要同时管理两条 TCP 连接。

```
int downstream_fd;  // 与客户端的连接

int upstream_fd;    // 与后端服务器的连接
```

这两条连接拥有各自独立的：

- Socket。
- 接收缓冲区。
- 发送缓冲区。
- 读写事件。
- 超时状态。
- 连接生命周期。

### 结合我们自己的 Windows 补丁代理

```
普通客户端            代理客户端             微软 CDN
    │                    │                     │
    │──── HTTP:8447 ────►│                     │
    │                    │──── HTTPS:443 ─────►│
    │                    │                     │
    │                    │◄──── 补丁数据 ──────│
    │◄──── 补丁数据 ─────│                     │
```

这里普通客户端属于 Downstream，微软 CDN 属于 Upstream。

------

# 二、反向代理为什么需要状态机？

假设让我们使用 C++ 实现一个最简单的反向代理。

```
void proxyRequest(int client_fd)
{
    auto request = recvRequest(client_fd);

    int server_fd = socket(AF_INET, SOCK_STREAM, 0);

    connect(server_fd, ...);

    sendRequest(server_fd, request);

    auto response = recvResponse(server_fd);

    sendResponse(client_fd, response);

    close(server_fd);
}
```

逻辑看起来非常简单。

但结合前两天学习的知识，你应该马上就能发现问题。

```
connect(...);        // 可能阻塞
sendRequest(...);    // 可能阻塞
recvResponse(...);   // 可能阻塞
sendResponse(...);   // 可能阻塞
```

假设后端服务器需要 5 秒才能返回响应，整个 Worker 就可能被阻塞 5 秒。

因此 NGINX 将整个代理过程拆分成多个可以独立等待和恢复的状态。

```
          Connecting
           建立连接
               │
               ▼
        SendingRequest
          发送请求
               │
               ▼
         ReadingHeader
          读取响应头
               │
               ▼
         StreamingBody
          转发响应体
               │
               ▼
              Done
```

这就是今天的核心设计——**Upstream 状态机**。

我们的实验在 [upstream_proxy.hpp](D:/my_project/ArchDesign/step2/week-03-nginx/day-018-upstream-proxy/code/upstream_proxy.hpp) 中定义了六个状态。

```
enum class UpstreamState
{
    kConnecting,
    kSendingRequest,
    kReadingHeader,
    kStreamingBody,
    kDone,
    kFailed
};
```

前四个是工作状态，后两个是终止状态。

真实 NGINX 主要通过事件处理函数指针的切换来表达这些状态，课程实验使用显式枚举，方便我们观察状态变化。

------

# 三、第一个状态：Connecting

## 3.1 非阻塞 connect

我们在学习 Muduo 的时候，已经接触过非阻塞 Socket。

```
int fd = socket(
    AF_INET,
    SOCK_STREAM | SOCK_NONBLOCK,
    0
);

int rc = connect(fd, ...);
```

这里的 `connect()` 存在三种主要结果。

| 返回结果                           | 含义         |
| ---------------------------------- | ------------ |
| `rc == 0`                          | 连接立即成功 |
| `rc == -1 && errno == EINPROGRESS` | 连接正在建立 |
| 其他错误                           | 连接立即失败 |

重点关注第二种。

```
if (errno == EINPROGRESS)
{
    state = UpstreamState::kConnecting;

    registerEvent(fd, EPOLLOUT);

    return;
}
```

此时 TCP 三次握手可能还没有完成。

```
NGINX Worker                       后端服务器
     │                                 │
     │──────────── SYN ───────────────►│
     │                                 │
     │ connect 返回 EINPROGRESS         │
     │                                 │
     ▼                                 │
处理其他请求                            │
     │                                 │
     │◄──────── SYN + ACK ─────────────│
     │                                 │
     │──────────── ACK ───────────────►│
     │                                 │
     ▼
epoll 通知连接事件
```

等待 TCP 握手的工作由操作系统完成，Worker 可以继续处理其他请求。

## 3.2 收到 EPOLLOUT 就代表连接成功了吗？

**不能这样判断。**

这是今天第一个非常重要的 Linux 网络编程知识点。

非阻塞 `connect()` 完成后，无论连接成功还是连接失败，都可能产生可写事件。

例如，连接一个没有进程监听的端口。

```
NGINX                        后端服务器
  │                              │
  │──────── SYN ────────────────►│
  │                              │
  │◄──────── RST ────────────────│
  │                              │
  ▼
epoll 返回事件
```

因此还需要检查 `SO_ERROR`。

查看 [upstream_proxy.cpp 第 263 行 (line 263)](D:/my_project/ArchDesign/step2/week-03-nginx/day-018-upstream-proxy/code/upstream_proxy.cpp#L263)。

```
int so_err = 0;

socklen_t len = sizeof(so_err);

int ret = getsockopt(
    upstream_fd_,
    SOL_SOCKET,
    SO_ERROR,
    &so_err,
    &len
);

if (ret != 0 || so_err != 0)
{
    // 连接失败
    return;
}

state_ = UpstreamState::kSendingRequest;
```

| SO_ERROR       | 含义       |
| -------------- | ---------- |
| `0`            | 连接成功   |
| `ECONNREFUSED` | 连接被拒绝 |
| `ETIMEDOUT`    | 连接超时   |
| `ENETUNREACH`  | 网络不可达 |

你可以将 `EPOLLOUT` 理解为一个需要进一步检查连接结果的通知。

------

# 四、第二个状态：SendingRequest

连接成功之后，就需要向上游发送 HTTP 请求。

例如客户端发送：

```
GET /user/info HTTP/1.1
Host: www.example.com
```

NGINX 可能会重新构造请求、修改 Header，然后发送给后端。

```
send(upstream_fd, data, size, 0);
```

这里同样存在一个经典问题。

**一次 `send()` 并不能保证将全部数据发送完成。**

假设现在需要发送 100 KB 的请求数据。

```
请求数据
┌──────────────────────────────────────────────┐
│                   100 KB                     │
└──────────────────────────────────────────────┘

第一次 send()
┌──────────────────┬───────────────────────────┐
│    已发送 40KB    │       剩余 60KB           │
└──────────────────┴───────────────────────────┘
                   ↑
               send_offset
```

此时内核发送缓冲区满了，下一次 `send()` 返回 `EAGAIN`。

我们应该保存当前发送进度。

```
size_t send_offset_ = 0;
```

然后在下一次可写事件到达时继续发送。

简化后的实现如下。

```
while (send_offset_ < request.size())
{
    ssize_t n = send(
        fd,
        request.data() + send_offset_,
        request.size() - send_offset_,
        MSG_NOSIGNAL
    );

    if (n > 0)
    {
        send_offset_ += n;
    }
    else if (errno == EINTR)
    {
        continue;
    }
    else if (errno == EAGAIN)
    {
        return;
    }
    else
    {
        handleError();
        return;
    }
}
```

数据全部发送完成后，切换状态。

```
state_ = UpstreamState::kReadingHeader;
```

同时将监听事件切换为以可读事件为主。

```
epoll_ctl(
    epoll_fd,
    EPOLL_CTL_MOD,
    upstream_fd,
    &read_event
);
```

这和 Muduo 中 `TcpConnection::handleWrite()` 对未发送完毕数据的处理思路非常相似。

------

# 五、第三个状态：ReadingHeader

假设上游服务器返回以下内容。

```
HTTP/1.1 200 OK
Content-Type: application/octet-stream
Content-Length: 104857600

<100MB 的补丁数据>
```

HTTP 响应由两部分组成。

```
┌───────────────────────────────┐
│ HTTP/1.1 200 OK               │
│ Content-Type: ...             │
│ Content-Length: 104857600     │
│                               │
├───────────────────────────────┤
│                               │
│          Response Body        │
│                               │
│             100 MB            │
│                               │
└───────────────────────────────┘
```

NGINX 必须先解析响应头，才能确定后续处理策略。

例如：

- HTTP 状态码是否成功？
- 是否需要处理重定向？
- 是否允许缓存？
- 响应体长度是多少？
- 是否使用 Chunked Transfer Encoding？
- 是否需要切换其他后端？

## 5.1 TCP 没有消息边界

假设上游第一次发送的数据为：

```
HTTP/1.1 200 OK\r\n
Content-Len
```

第二次才收到：

```
gth: 100\r\n
\r\n
Hello World
```

代理需要不断累积数据，直到解析出完整的响应头。

今天的实验中采用了简化实现。

[upstream_proxy.cpp 第 349 行 (line 349)](D:/my_project/ArchDesign/step2/week-03-nginx/day-018-upstream-proxy/code/upstream_proxy.cpp#L349)

```
const auto hdr_end =
    upstream_buf_.find("\r\n\r\n");

if (hdr_end != std::string::npos)
{
    auto header =
        upstream_buf_.substr(0, hdr_end + 4);

    auto body =
        upstream_buf_.substr(hdr_end + 4);

    // 解析状态码
    outcome_.http_status = parseStatusCode(header);

    // 解析正文长度
    expected_content_length_ =
        parseContentLength(header);
}
```

注意，同一次 `recv()` 可能同时收到响应头和部分响应体。

这些已经收到的 Body 数据也需要保留并正确转发。

------

# 六、第四个状态：StreamingBody

假设现在需要下载一个 4 GB 的补丁文件。

难道 NGINX 需要先在内存中申请 4 GB 空间，把补丁完整下载下来，再发送给客户端吗？

显然没有这个必要。

更合理的处理方式是边接收、边转发。

```
            上游 CDN
                │
                │ recv()
                ▼
        ┌───────────────┐
        │ NGINX Buffer  │
        └───────────────┘
                │
                │ send()
                ▼
              客户端
```

简化后的逻辑如下。

```
char buffer[8192];

ssize_t n = recv(
    upstream_fd,
    buffer,
    sizeof(buffer),
    0
);

if (n > 0)
{
    sendToDownstream(buffer, n);
}
```

这里的 `sendToDownstream()` 还需要处理部分写入、缓冲区和可写事件。

现在又产生了一个问题：

假设 CDN 的下载速度为 100 MB/s，客户端只能接收 1 MB/s，剩余的数据应该如何处理？

这个问题就是我们下一节课 Day 019 要重点学习的内容——**代理缓冲与背压（Backpressure）**。

今天先集中讨论代理状态转换和错误处理。

------

# 七、反向代理中的三种超时

在我们公司 Windows 补丁代理的 `V90_SP3_PATCH2_WIN_IO` 分支中，我重新核对了 8447 端口的配置。

```
proxy_connect_timeout 60s;
proxy_send_timeout    500s;
proxy_read_timeout    500s;
```

现在你应该能够从状态机角度理解这三个参数。

```
       Connecting
           │
           │ proxy_connect_timeout
           ▼
     SendingRequest
           │
           │ proxy_send_timeout
           ▼
      ReadingHeader
           │
           │ proxy_read_timeout
           ▼
      StreamingBody
           │
           │ proxy_read_timeout
           ▼
          Done
```

| 配置                    | 控制的操作           |
| ----------------------- | -------------------- |
| `proxy_connect_timeout` | 与上游服务器建立连接 |
| `proxy_send_timeout`    | 向上游发送请求       |
| `proxy_read_timeout`    | 从上游读取响应       |

这里有一个非常容易产生误解的地方。

## 7.1 proxy_read_timeout 是整个下载的最长时间吗？

假设配置为：

```
proxy_read_timeout 500s;
```

现在下载一个补丁耗时 30 分钟，会不会因为超过 500 秒而超时？

**只要持续正常读取上游数据，就不会仅仅因为总下载时间超过 500 秒而触发这个超时。**

它控制的是连续两次上游读取操作之间的等待时间。

```
第 0s       收到数据
第 100s     收到数据
第 300s     收到数据
第 600s     收到数据
第 900s     收到数据
第 1200s    收到数据
```

虽然总耗时已经超过 500 秒，但是相邻读取操作之间没有超过规定时间。

`proxy_send_timeout` 也具有类似的语义。

参考：[NGINX 官方 Proxy 模块文档](https://nginx.org/en/docs/http/ngx_http_proxy_module.html#proxy_read_timeout)。

这对于我们的大文件补丁下载场景非常重要。

------

# 八、502 和 504 到底有什么区别？

这是今天必须掌握的一个知识点。

## 8.1 502 Bad Gateway

假设 NGINX 尝试连接一个没有启动的后端服务。

```
客户端             NGINX             后端
   │                 │                 │
   │──── 请求 ──────►│                 │
   │                 │──── connect ───►│
   │                 │                 ×
   │                 │◄── 连接被拒绝 ──│
   │                 │
   │◄──── 502 ───────│
```

可能的原因包括：

- 上游服务没有启动。
- 上游端口配置错误。
- 上游返回了无法解析的响应头。
- 上游在完整返回响应头之前异常断开连接。

在没有其他可用后端、缓存等恢复路径的情况下，NGINX 通常返回 `502 Bad Gateway`。

## 8.2 504 Gateway Timeout

假设上游服务器正常运行，TCP 连接也成功建立了。

但是后端处理业务时卡住了。

```
客户端             NGINX             后端
   │                 │                 │
   │──── 请求 ──────►│                 │
   │                 │──── 请求 ──────►│
   │                 │                 │
   │                 │       数据库查询卡住
   │                 │                 │
   │                 │     等待超时    │
   │                 │                 │
   │◄──── 504 ───────│                 │
```

此时会产生 `504 Gateway Timeout`。

另外，建立上游连接超时也可能返回 504。

| 状态码 | 典型含义                       |
| ------ | ------------------------------ |
| 500    | 服务器内部处理错误             |
| 502    | 网关连接上游失败或收到无效响应 |
| 503    | 服务暂时不可用                 |
| 504    | 网关等待上游操作超时           |

这些是典型情况，并非所有配置下的唯一映射。例如后端自己也可以返回这些状态码。

------

# 九、如果第一台后端服务器失败了怎么办？

这就涉及 NGINX 的故障转移机制。

## 9.1 proxy_next_upstream

假设我们有三个后端服务器。

```
upstream backend {
    server 192.168.1.101:8080;
    server 192.168.1.102:8080;
    server 192.168.1.103:8080;
}

location /api/ {
    proxy_pass http://backend;

    proxy_next_upstream error timeout;
    proxy_next_upstream_tries 3;
}
```

当第一个后端发生连接错误时，NGINX 可以尝试下一个节点。

```
                     ┌──► Backend A  × 连接失败
                     │
客户端 ──► NGINX ────┼──► Backend B  × 超时
                     │
                     └──► Backend C  ✓ 200 OK
```

客户端最终可能只看到一次成功的响应。

在今天的 C++ 实验中，核心实现位于 [upstream_proxy.cpp 第 251 行 (line 251)](D:/my_project/ArchDesign/step2/week-03-nginx/day-018-upstream-proxy/code/upstream_proxy.cpp#L251)。

```
bool canRetry(bool is_timeout)
{
    if (outcome_.header_sent)
    {
        outcome_.retried_after_header_blocked = true;
        return false;
    }

    if (next_peer_idx_ >= peers_.size())
    {
        return false;
    }

    return is_timeout
        ? policy_.retry_on_timeout
        : policy_.retry_on_error;
}
```

这里最重要的是第一行判断。

```
if (outcome_.header_sent)
{
    return false;
}
```

为什么响应头已经发送之后，就不能再尝试其他后端了？

这就是今天最重要的架构知识点。

------

# 十、响应头是代理重试的关键边界

假设后端返回了如下响应。

```
HTTP/1.1 200 OK
Content-Length: 100

PARTIAL_16_BYTES
```

上游承诺返回 100 字节，但实际只返回了 16 字节，之后就卡死了。

而且这 16 字节和响应头已经发送给客户端。

```
客户端             NGINX             Backend A
   │                 │                   │
   │                 │◄──── 200 OK ──────│
   │◄──── 200 OK ────│                   │
   │                 │                   │
   │                 │◄──── 16 Bytes ────│
   │◄──── 16 Bytes ──│                   │
   │                 │                   │
   │                 │        上游超时    ×
```

此时 NGINX 应该怎么办？

## 10.1 能否再发送一个 504？

假设这样做，客户端实际收到的内容将变为：

```
HTTP/1.1 200 OK
Content-Length: 100

PARTIAL_16_BYTESHTTP/1.1 504 Gateway Timeout
```

客户端已经根据第一个响应头进入了读取正文的状态。

后面发送的 `HTTP/1.1 504 Gateway Timeout` 将被当作文件内容的一部分。

如果这是一个 Windows 补丁文件，最终文件内容就会发生损坏。

## 10.2 能否重新连接另一台服务器？

假设此时切换至 Backend B，并重新获取完整文件。

```
Backend A 返回：

ABCDEFGHIJKLMNOP

Backend B 从头返回：

ABCDEFGHIJKLMNOPQRSTUVWXYZ...
```

如果直接继续发送给客户端，最终文件将变为：

```
ABCDEFGHIJKLMNOPABCDEFGHIJKLMNOPQRSTUVWXYZ...
```

内容重复了。

**这是不是让你想起了我们之前处理的补丁文件大小正确、SHA-1 校验却失败的问题？**

两者的具体根因不同，但都涉及同一个问题——后续获得的数据必须与已经发送的数据在字节位置和内容版本上保持一致。

## 10.3 正确的处理方式

对于普通 HTTP/1.1 代理，已经提交响应后再发生无法恢复的上游错误，通常只能终止当前响应流。

```
HTTP/1.1 200 OK
Content-Length: 100

PARTIAL_16_BYTES
<EOF>
```

客户端通过实际收到的长度与 `Content-Length` 不一致，发现下载不完整。

之后由客户端决定是否重新发起请求，例如：

```
Range: bytes=16-
```

如果需要可靠的断点续传，还需要验证服务器返回的 `206`、`Content-Range` 以及文件版本一致性。

[NGINX 官方文档](https://nginx.org/en/docs/http/ngx_http_proxy_module.html#proxy_next_upstream)也明确说明，向客户端发送响应数据之后，就无法通过普通的上游切换机制修复当前响应。

------

# 十一、实际实验验证

我刚刚已经在 WSL 中运行了今天的三个实验。

此外，我还增加了一个临时对照实验，让两个超时场景都拥有一台正常工作的备用服务器。

使用相同的配置：

```
policy.read_timeout_ms = 150;
policy.retry_on_timeout = true;
```

## 实验一：连接被拒绝

```
status=502
ended_layer=upstream_connect
attempts=1
header_sent=0
err=Connection refused
```

增加一个健康的备用服务器之后：

```
status=200
attempts=2
selected=healthy-peer
```

成功完成故障转移。

## 实验二：响应头发送前超时

后端接受了请求，但是没有返回任何响应头。

没有备用服务器时：

```
status=504
ended_layer=upstream_read_header
header_sent=0
```

增加备用服务器后，我实际得到：

```
attempts=2
backup=1
ended=completed

HTTP/1.1 200 OK
Content-Length: 9

backup ok
```

备用服务器成功接管请求。

## 实验三：响应头发送后超时

第一台服务器发送了 200 响应头和 16 字节正文，之后停止发送数据。

实际结果：

```
attempts=1
backup=0
ended=upstream_read_body
err=body_read_timeout

HTTP/1.1 200 OK
Content-Length: 100

PARTIAL_16_BYTES
```

即使有健康的备用服务器，即使开启了超时重试，NGINX 教学模型依然没有访问备用节点。

汇总如下。

| 故障场景         | 已提交上游响应头 | 有备用节点 | 实验结果             |
| ---------------- | ---------------- | ---------- | -------------------- |
| 连接被拒绝       | 否               | 否         | 502                  |
| 连接被拒绝       | 否               | 是         | 重试成功，200        |
| 等待响应头超时   | 否               | 否         | 504                  |
| 等待响应头超时   | 否               | 是         | 重试成功，200        |
| 传输响应体时超时 | 是               | 是         | 200 + 部分数据 + EOF |

**HTTP 状态码为 200，并不能证明整个文件已经成功下载。**

这个结论对于我们的补丁下载业务尤其重要。

------

# 十二、没有发送响应头，就一定可以重试吗？

也不一定。

我们考虑一个支付接口。

```
POST /payment
客户端             NGINX              Backend A
   │                 │                    │
   │──── 支付请求 ───►│                    │
   │                 │──── 支付请求 ─────►│
   │                 │                    │
   │                 │                 扣款成功
   │                 │                    │
   │                 │           返回响应前崩溃
   │                 │                    ×
```

此时 NGINX 尚未向客户端发送响应头。

如果立即重试 Backend B：

```
Backend A：扣款 100 元
Backend B：扣款 100 元
```

用户就可能被重复扣款。

这涉及分布式系统中的一个重要概念。

**幂等性（Idempotency）。**

| 请求方法 | HTTP 语义上是否幂等 |
| -------- | ------------------- |
| GET      | 是                  |
| HEAD     | 是                  |
| PUT      | 是                  |
| DELETE   | 是                  |
| POST     | 通常否              |
| PATCH    | 通常否              |

真实 NGINX 默认对已经发送到上游的 `POST`、`PATCH`、`LOCK` 等非幂等请求限制自动重试。还需要考虑请求体是否能够重新发送。

因此，完整的重试决策至少需要考虑：

```
bool canRetry()
{
    return !responseCommitted
        && hasNextPeer
        && retryPolicyAllows
        && requestCanReplay
        && operationSafeToRetry
        && retryBudgetAvailable;
}
```

这段是概念性伪代码。

今天的教学实验只使用 GET 请求，对重试条件进行了简化。

------

# 十三、真实 NGINX 是如何组织这套架构的？

NGINX 内部还有一个非常值得学习的设计，它将通用的代理通信逻辑和具体的应用层协议处理逻辑分开。

```
              HTTP Phase Engine
                       │
                    CONTENT
                       │
           ngx_http_proxy_handler
                       │
                       ▼
             Upstream Framework
          ┌─────────────────────────┐
          │ 选择后端                 │
          │ 建立连接                 │
          │ 非阻塞读写               │
          │ 超时管理                 │
          │ 故障转移                 │
          │ 缓冲管理                 │
          └────────────┬────────────┘
                       │
             协议相关回调函数
                       │
         ┌─────────────┼─────────────┐
         ▼             ▼             ▼
      HTTP Proxy    FastCGI        uWSGI
```

在真实的 [ngx_http_proxy_module.c](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/modules/ngx_http_proxy_module.c) 中，可以看到这样的代码。

```
u->create_request =
    ngx_http_proxy_create_request;

u->process_header =
    ngx_http_proxy_process_status_line;

u->finalize_request =
    ngx_http_proxy_finalize_request;
```

具体的 HTTP Proxy 模块向通用 Upstream 框架注册自己的协议处理函数。

如果使用现代 C++ 实现，可以设计成：

```
class UpstreamProtocol
{
public:
    virtual ~UpstreamProtocol() = default;

    virtual void createRequest(Request&) = 0;

    virtual int processHeader(Buffer&) = 0;

    virtual void finalizeRequest() = 0;
};
```

然后针对不同协议提供具体实现。

```
class HttpProxy : public UpstreamProtocol
{
    // HTTP 协议处理
};

class FastCGIProxy : public UpstreamProtocol
{
    // FastCGI 协议处理
};
```

通用的连接、超时和重试机制就可以复用。

这与我们之前学习的策略模式、回调机制以及依赖倒置原则有很多相通之处。

------

# 十四、如何阅读今天的代码？

今天建议重点阅读 [upstream_proxy.cpp](D:/my_project/ArchDesign/step2/week-03-nginx/day-018-upstream-proxy/code/upstream_proxy.cpp)。

按照下面的顺序阅读。

| 顺序 | 函数                                                         | 重点                    |
| ---- | ------------------------------------------------------------ | ----------------------- |
| 1    | [UpstreamState](D:/my_project/ArchDesign/step2/week-03-nginx/day-018-upstream-proxy/code/upstream_proxy.hpp) | 状态、策略、执行结果    |
| 2    | [execute() (line 129)](D:/my_project/ArchDesign/step2/week-03-nginx/day-018-upstream-proxy/code/upstream_proxy.cpp#L129) | epoll 事件循环          |
| 3    | [startNextPeer() (line 198)](D:/my_project/ArchDesign/step2/week-03-nginx/day-018-upstream-proxy/code/upstream_proxy.cpp#L198) | 非阻塞连接、选择后端    |
| 4    | [handleUpstreamEvent() (line 263)](D:/my_project/ArchDesign/step2/week-03-nginx/day-018-upstream-proxy/code/upstream_proxy.cpp#L263) | SO_ERROR、读写状态转换  |
| 5    | [readUpstreamBytes() (line 317)](D:/my_project/ArchDesign/step2/week-03-nginx/day-018-upstream-proxy/code/upstream_proxy.cpp#L317) | HTTP 响应头与响应体分离 |
| 6    | [canRetry() (line 251)](D:/my_project/ArchDesign/step2/week-03-nginx/day-018-upstream-proxy/code/upstream_proxy.cpp#L251) | 故障转移条件            |
| 7    | [handleTimeout() (line 394)](D:/my_project/ArchDesign/step2/week-03-nginx/day-018-upstream-proxy/code/upstream_proxy.cpp#L394) | 不同阶段的超时处理      |
| 8    | [proxy_scenarios.cpp](D:/my_project/ArchDesign/step2/week-03-nginx/day-018-upstream-proxy/code/proxy_scenarios.cpp) | 三种故障场景验证        |

阅读时注意，课程实验使用独立的 `epoll` 管理单次代理会话，下游使用 `socketpair` 模拟客户端，上游使用真实的回环 TCP 连接。它主要用于展示代理状态机，尚未实现真实 NGINX 的完整并发调度和下游非阻塞缓冲机制。

本次三个课程测试全部通过，额外的故障转移对照实验也已完成，临时构建文件已清理，没有修改仓库源码。

------

# 十五、今天最应该掌握的知识点

| 知识点         | 核心理解                         |
| -------------- | -------------------------------- |
| Upstream       | NGINX 作为客户端访问后端服务器   |
| 非阻塞 connect | `EINPROGRESS` 后等待事件         |
| SO_ERROR       | 判断异步连接最终是否成功         |
| 部分写入       | 保存发送偏移量，等待可写事件恢复 |
| 响应头解析     | TCP 没有消息边界，需要累积解析   |
| 超时管理       | 区分建连、发送、读取阶段         |
| 故障转移       | 在满足重试条件时选择其他后端     |
| header_sent    | 响应提交后的不可逆边界           |
| 幂等性         | 防止重试造成重复业务操作         |

最后，我想给你留下一个比之前更贴近我们实际项目的问题。

假设现在有以下场景：

```
微软 CDN
    │
    │ 100 MB/s
    ▼
NGINX 代理客户端
    │
    │ 1 MB/s
    ▼
普通 Windows 客户端
```

NGINX 已经向普通客户端发送了 `200 OK`，并且正在持续下载一个 4 GB 补丁文件。

如果你是这个代理服务器的设计者，你会如何处理上下游之间每秒约 99 MB 的速度差？

- 全部放到内存中？
- 将多余的数据写入磁盘？
- 暂停监听上游 Socket 的可读事件？
- 依赖 TCP 自身的流量控制？

这个问题就是下一节课 NGINX 代理缓冲、临时文件和背压机制的核心。