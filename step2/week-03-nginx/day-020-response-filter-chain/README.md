# NGINX 第六课：响应过滤器链（Response Filter Chain）

今天进入 [Day 020 · 响应过滤器链](D:/my_project/ArchDesign/step2/week-03-nginx/day-020-response-filter-chain/README.md)。

经过前面五节课的学习，我们已经基本了解了 NGINX 如何接收请求、处理请求、转发请求，以及如何管理上下游的数据传输。

| 课程       | 核心机制         | 解决的问题               |
| ---------- | ---------------- | ------------------------ |
| 第一课     | Master + Worker  | 进程管理与平滑重载       |
| 第二课     | Phase Engine     | 请求处理流程             |
| 第三课     | Memory Pool      | 请求生命周期内的内存管理 |
| 第四课     | Upstream         | 异步访问后端服务器       |
| 第五课     | Event Pipe       | 缓冲、临时文件与背压     |
| **第六课** | **Filter Chain** | **响应数据的加工与发送** |

这一课主要涉及三个方面的知识。

- 软件架构中的责任链模式（Chain of Responsibility）。
- 流式数据处理（Stream Processing）。
- HTTP 协议中的分块传输与响应头管理。

其中，责任链的设计非常值得你以后在 C++ 工程中借鉴。

------

# 一、引入问题

假设现在后端服务器返回了一个 HTTP 响应。

```
HTTP/1.1 200 OK
Content-Type: text/plain
Content-Length: 16

hello HOST world
```

现在产品经理提出了几个需求。

1. 将响应正文中的 `HOST` 替换为 `cdn.example.com`。
2. 对响应正文进行 gzip 压缩，减少网络传输量。
3. 支持 HTTP/1.1 分块传输。
4. 合并小块数据，减少系统调用次数。
5. 将最终数据发送给客户端。

整体流程如下。

```
          Backend
             │
             ▼
     hello HOST world
             │
             ▼
         文本替换
             │
             ▼
 hello cdn.example.com world
             │
             ▼
         gzip 压缩
             │
             ▼
       Chunked 编码
             │
             ▼
         合并写出
             │
             ▼
           Client
```

假如让我们直接实现，可能会写出下面的代码。

```
void sendResponse(Response& response)
{
    if (config.enableReplace)
    {
        replaceText(response);
    }

    if (config.enableGzip)
    {
        compress(response);
    }

    if (config.enableChunked)
    {
        encodeChunked(response);
    }

    writeToClient(response);
}
```

目前来看并没有什么问题。

但是，随着 NGINX 功能越来越丰富，又要增加：

- Range 范围请求
- 字符集转换
- 响应头追加
- 图片处理
- SSI 服务端内容拼接
- gzip 解压
- 第三方扩展模块

那么这个函数就会变得越来越臃肿。

同时，每增加一种新功能，都需要修改核心发送逻辑。

NGINX 采用的解决方案就是 **Filter Chain，过滤器链**。

------

# 二、Filter Chain 的架构设计

NGINX 将每个响应处理功能封装为一个独立的 Filter。

```
               Response
                   │
                   ▼
          ┌────────────────┐
          │   Sub Filter   │  文本替换
          └────────┬───────┘
                   ▼
          ┌────────────────┐
          │  Gzip Filter   │  数据压缩
          └────────┬───────┘
                   ▼
          ┌────────────────┐
          │ Chunked Filter │  分块编码
          └────────┬───────┘
                   ▼
          ┌────────────────┐
          │  Write Filter  │  数据发送
          └────────┬───────┘
                   ▼
                 Socket
```

每个 Filter 只需要关心两个事情。

1. 完成自己负责的数据处理。
2. 将处理后的数据交给下一个 Filter。

用 C++ 模拟一下。

```
class Filter
{
public:
    virtual ~Filter() = default;

    virtual void process(Response& response) = 0;

    void setNext(Filter* next)
    {
        next_ = next;
    }

protected:
    Filter* next_ = nullptr;
};
```

文本替换模块：

```
class ReplaceFilter : public Filter
{
public:
    void process(Response& response) override
    {
        replaceText(response);

        if (next_)
        {
            next_->process(response);
        }
    }
};
```

压缩模块：

```
class GzipFilter : public Filter
{
public:
    void process(Response& response) override
    {
        compress(response);

        if (next_)
        {
            next_->process(response);
        }
    }
};
```

最后组装起来。

```
ReplaceFilter replace;
GzipFilter gzip;
ChunkedFilter chunked;
WriteFilter write;

replace.setNext(&gzip);
gzip.setNext(&chunked);
chunked.setNext(&write);
```

调用方只需要执行：

```
replace.process(response);
```

整个响应处理链便会自然执行下去。

这就是经典的**责任链模式**，在这里也具有流水线模式的特点。

------

# 三、NGINX 源码中如何实现责任链？

NGINX 使用 C 语言开发，没有 C++ 的虚函数和继承机制。

因此它采用了一个更加轻量的实现方式。

**函数指针 + 静态变量。**

## 3.1 定义过滤器函数指针

NGINX 中有两种非常重要的函数指针类型。

```
typedef ngx_int_t (*ngx_http_output_header_filter_pt)(
    ngx_http_request_t* r
);

typedef ngx_int_t (*ngx_http_output_body_filter_pt)(
    ngx_http_request_t* r,
    ngx_chain_t* chain
);
```

如果使用现代 C++ 来表示，可以写成：

```
using HeaderFilter = int (*)(Request*);

using BodyFilter = int (*)(Request*, Chain*);
```

随后定义两条过滤器链的入口。

```
ngx_http_top_header_filter;

ngx_http_top_body_filter;
```

它们分别代表：

- 响应头过滤器链的入口。
- 响应体过滤器链的入口。

------

## 3.2 过滤器是如何注册的？

我们直接来看真实 NGINX 中 `sub_filter` 模块的注册代码。

源码：[ngx_http_sub_filter_module.c 第 952 行](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/modules/ngx_http_sub_filter_module.c#L952)。

```
ngx_http_next_header_filter =
    ngx_http_top_header_filter;

ngx_http_top_header_filter =
    ngx_http_sub_header_filter;

ngx_http_next_body_filter =
    ngx_http_top_body_filter;

ngx_http_top_body_filter =
    ngx_http_sub_body_filter;
```

是不是非常熟悉？

这就是数据结构中最经典的**单链表头插法**。

我们将其简化一下。

```
next = top;

top = current;
```

只不过普通链表中保存的是节点地址，这里保存的是函数地址。

## 3.3 手动模拟注册过程

假设现在依次注册四个模块。

```
1. WriteFilter
2. ChunkedFilter
3. GzipFilter
4. SubFilter
```

### 第一次注册 WriteFilter

```
top
 │
 ▼
WriteFilter
```

### 第二次注册 ChunkedFilter

```
top
 │
 ▼
ChunkedFilter ──► WriteFilter
```

### 第三次注册 GzipFilter

```
top
 │
 ▼
GzipFilter ──► ChunkedFilter ──► WriteFilter
```

### 第四次注册 SubFilter

```
top
 │
 ▼
SubFilter ──► GzipFilter ──► ChunkedFilter ──► WriteFilter
```

最终形成的顺序为：

| 注册顺序      | 执行顺序      |
| ------------- | ------------- |
| WriteFilter   | SubFilter     |
| ChunkedFilter | GzipFilter    |
| GzipFilter    | ChunkedFilter |
| SubFilter     | WriteFilter   |

**先注册的模块后执行，后注册的模块先执行。**

NGINX 在构建时安排模块顺序，在配置初始化阶段执行这些注册操作。

真实的模块顺序可以查看 [NGINX auto/modules](https://github.com/nginx/nginx/blob/release-1.28.0/auto/modules#L145)。

------

## 3.4 为什么这种实现比较巧妙？

我们用一个完整的 C++ 函数指针示例来看。

```
using Filter = void (*)(Response&);

Filter top_filter = nullptr;

Filter gzip_next = nullptr;
Filter replace_next = nullptr;

void writeFilter(Response& response)
{
    sendToClient(response);
}

void gzipFilter(Response& response)
{
    compress(response);

    gzip_next(response);
}

void replaceFilter(Response& response)
{
    replaceText(response);

    replace_next(response);
}
```

初始化：

```
void initFilters()
{
    top_filter = writeFilter;

    gzip_next = top_filter;
    top_filter = gzipFilter;

    replace_next = top_filter;
    top_filter = replaceFilter;
}
```

使用：

```
top_filter(response);
```

这种设计有几个优点。

- 无须为每个请求创建完整的过滤器链。
- 无须为每个过滤器实例额外分配链表节点。
- 模块之间通过统一函数签名解耦。
- 正常请求执行期间无须加锁修改过滤器链。
- 每个模块可以自行决定是否执行自己的功能。

不过，这里有一个非常重要的架构细节。

**过滤器的函数调用关系可以共享，每个请求的处理状态必须独立保存。**

例如两个请求同时进行 gzip 压缩，它们必须拥有各自的压缩上下文。

```
             GzipFilter 函数
                    │
          ┌─────────┴─────────┐
          ▼                   ▼
    Request A             Request B
    gzip_ctx_A            gzip_ctx_B
    Memory Pool A         Memory Pool B
```

这又和第三课中学习的请求内存池联系起来了。

------

# 四、为什么需要两条过滤器链？

这是本节课第一个真正需要理解的设计问题。

NGINX 将响应过滤器划分为两条链。

```
Header Filter Chain    响应头过滤器链

Body Filter Chain      响应体过滤器链
```

它们的执行时机不同。

```
              收到上游响应头
                     │
                     ▼
            Header Filter Chain
                     │
                     ▼
              生成最终响应头
                     │
                     ▼
              收到第一批正文
                     │
                     ▼
             Body Filter Chain
                     │
                     ▼
              收到第二批正文
                     │
                     ▼
             Body Filter Chain
                     │
                    ...
                     │
                     ▼
              收到最后一批正文
                     │
                     ▼
             Body Filter Chain
                     │
                     ▼
                   结束
```

对于一个普通 HTTP 响应，可以简单理解为：

**Header Filter 执行一次，Body Filter 可以执行很多次。**

对应真实源码中的两个入口：

- [ngx_http_send_header()](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_core_module.c#L1708)
- [ngx_http_output_filter()](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_core_module.c#L1728)

------

## 4.1 为什么不能等整个响应处理完成再发送响应头？

还记得上一节课那个 4 GB 的 Windows 补丁吗？

如果一定要先处理完全部正文才能发送响应头：

```
接收完整 4 GB
      ↓
处理完整 4 GB
      ↓
确定响应长度
      ↓
发送响应头
      ↓
发送响应体
```

那么客户端可能需要等待很长时间才能收到第一个字节，而且代理还需要额外的存储空间。

因此，NGINX 需要支持流式处理。

```
收到响应头 ──► 处理响应头 ──► 输出响应头

收到 4KB ───► 处理 4KB ───► 输出数据

收到 4KB ───► 处理 4KB ───► 输出数据

收到 4KB ───► 处理 4KB ───► 输出数据
```

但是这样就会遇到一个新的问题。

**如果正文经过替换、压缩之后长度发生变化，在发送响应头时，如何提前知道最终的 Content-Length？**

------

# 五、Content-Length 与 Chunked

这是本节课最核心的 HTTP 协议知识。

## 5.1 Content-Length 为什么会失效？

假设上游响应如下。

```
HTTP/1.1 200 OK
Content-Length: 16

hello HOST world
```

现在执行文本替换。

```
replace("HOST", "cdn.example.com");
```

替换后的结果：

```
hello cdn.example.com world
```

| 内容                          | 长度    |
| ----------------------------- | ------- |
| `hello HOST world`            | 16 字节 |
| `hello cdn.example.com world` | 27 字节 |

如果 NGINX 仍然将原始响应头发送给客户端：

```
HTTP/1.1 200 OK
Content-Length: 16

hello cdn.example.com world
```

客户端会按照 16 字节来解析响应。

```
hello cdn.exampl | e.com world
────────────────   ───────────
  客户端认为的正文     多出来的数据
```

这不仅可能导致响应内容被截断，还可能干扰 HTTP Keep-Alive 连接中后续响应的解析。

------

## 5.2 NGINX 如何解决？

凡是可能改变响应体长度、又无法提前确定新长度的过滤器，都应该在 Header Filter 阶段使原始长度失效。

例如 gzip 模块会调用：

```
ngx_http_clear_content_length(r);
```

核心操作可以理解为：

```
r->headers_out.content_length_n = -1;
```

真实实现还会清除相关的原始响应头节点。

注意这里使用的是 `-1`。

| 数值   | 含义                 |
| ------ | -------------------- |
| `1024` | 正文长度为 1024 字节 |
| `0`    | 正文长度为零         |
| `-1`   | 正文长度未知         |

源码参考 [ngx_http_gzip_filter_module.c](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/modules/ngx_http_gzip_filter_module.c#L269)。

随后，当响应头继续传递到 Chunked Filter 时，它发现长度未知，在满足 HTTP/1.1 分块传输条件时，就可以启用：

```
Transfer-Encoding: chunked
```

这样就无须提前知道完整响应体的长度。

------

## 5.3 Chunked 到底是什么？

假设我们需要发送两段数据。

```
hello
world
```

采用普通定长传输时：

```
HTTP/1.1 200 OK
Content-Length: 10

helloworld
```

采用 Chunked 分块传输时：

```
HTTP/1.1 200 OK
Transfer-Encoding: chunked

5
hello
5
world
0
```

实际字节流：

```
"5\r\n"
"hello\r\n"
"5\r\n"
"world\r\n"
"0\r\n\r\n"
```

每块数据的格式如下。

```
┌─────────────────────┐
│ 数据长度（十六进制）  │
├─────────────────────┤
│ \r\n                │
├─────────────────────┤
│ 实际数据             │
├─────────────────────┤
│ \r\n                │
└─────────────────────┘
```

最后发送一个长度为零的块。

```
0\r\n\r\n
```

表示正文传输结束，这里假设没有额外的 Trailer 字段。

一些典型的长度表示：

| 实际数据长度 | Chunk 长度字段 |
| ------------ | -------------- |
| 5            | `5`            |
| 10           | `a`            |
| 16           | `10`           |
| 27           | `1b`           |
| 4096         | `1000`         |

这样，即使 NGINX 正在处理一个完全不知道最终长度的数据流，也能够持续向客户端发送数据。

这套编码属于 HTTP/1.1。HTTP/2 使用 DATA 帧和 END_STREAM 等机制，不使用这种 Chunked 编码。

参考 [RFC 9112 · Chunked Transfer Coding](https://www.rfc-editor.org/rfc/rfc9112.html#section-7.1)。

------

# 六、为什么过滤器的执行顺序不能随便调整？

现在我们已经了解了文本替换、压缩、Chunked 编码的作用。

假设需要同时使用这三个功能，正确的数据处理顺序应该是：

```
文本替换 → 压缩 → Chunked 编码 → Write
```

我们分别看看颠倒顺序会发生什么。

## 6.1 先执行 Chunked，再执行文本替换

原始数据：

```
hello HOST world
```

长度为 16 字节，十六进制表示为 `10`。

执行 Chunked 后：

```
10\r\n
hello HOST world\r\n
0\r\n\r\n
```

随后执行文本替换：

```
10\r\n
hello cdn.example.com world\r\n
0\r\n\r\n
```

发现问题了吗？

```
声明长度    0x10 = 16
实际长度    0x1b = 27
```

客户端解析直接出错。

正确的结果应该是：

```
1b\r\n
hello cdn.example.com world\r\n
0\r\n\r\n
```

所以所有可能改变数据长度的操作，都应该在最终的 Chunked 编码之前完成。

------

## 6.2 先压缩，再执行文本替换

假设原始数据为：

```
AAAAAHOSTBBBBB
```

为了方便理解，我们课程中使用了 RLE（Run-Length Encoding，游程编码）来模拟 gzip。

可以简单理解为将连续重复的字符编码为数量和字符。

```
AAAAAHOSTBBBBB

      ↓ RLE

5A 1H 1O 1S 1T 5B
```

此时再去查找：

```
data.find("HOST");
```

就很可能找不到了。

因为原本连续出现的四个字符已经被编码拆开。

正确顺序：

```
AAAAAHOSTBBBBB
        ↓
AAAAAcdn.example.comBBBBB
        ↓
       压缩
```

错误顺序：

```
AAAAAHOSTBBBBB
        ↓
       压缩
        ↓
  查找 HOST 失败
```

更麻烦的是，这种错误可能不会造成程序崩溃，甚至客户端仍然能够正常解压数据。

只是业务上要求的文本替换没有生效。

这类静默错误通常比直接报错更难定位。

------

## 6.3 完整的双链协作过程

假设启用了文本替换、gzip 和 Chunked。

| Filter          | Header 阶段                       | Body 阶段              |
| --------------- | --------------------------------- | ---------------------- |
| SubFilter       | 清除原始 Content-Length           | 替换正文文本           |
| GzipFilter      | 设置 Content-Encoding，清除旧长度 | 压缩正文               |
| ChunkedFilter   | 判断是否启用分块传输              | 添加分块长度和结束标记 |
| Terminal Filter | 序列化响应头                      | 合并并发送数据         |

两条链通过同一个请求对象 `ngx_http_request_t` 以及模块上下文共享处理状态。

```
Header Filter Chain

Sub ──► Gzip ──► Chunked ──► Header Filter
 │        │          │
 │        │          │
 ▼        ▼          ▼
┌──────────────────────────────────────┐
│            Request Context           │
│                                      │
│ content_length_n = -1                │
│ content_encoding = gzip              │
│ chunked = true                       │
└──────────────────────────────────────┘
 │        │          │
 ▼        ▼          ▼
Sub ──► Gzip ──► Chunked ──► Write Filter

Body Filter Chain
```

这就是两条过滤器链协同工作的关键。

------

# 七、Write Filter 如何减少系统调用？

假设现在我们的后端程序每次生成 4 字节数据。

```
aaaa
bbbb
cccc
dddd
eeee
```

最简单的实现方案：

```
send(fd, "aaaa", 4, 0);
send(fd, "bbbb", 4, 0);
send(fd, "cccc", 4, 0);
send(fd, "dddd", 4, 0);
send(fd, "eeee", 4, 0);
```

仅仅发送 20 字节的正文，就进行了 5 次系统调用。

在高并发场景下，这类细碎的写操作会引入额外开销。

NGINX 提供了一个配置参数：

```
postpone_output 1460;
```

可以将它理解为小块输出的合并阈值。

真实源码位于 [ngx_http_write_filter_module.c](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_write_filter_module.c#L199)。

核心逻辑简化如下。

```
if (!last &&
    !flush &&
    in &&
    size < postpone_output)
{
    return NGX_OK;
}
```

当数据量还比较小，同时没有强制刷新和响应结束标志时，就可以暂时将这些数据保留下来。

```
第一次          [aaaa]

第二次          [aaaa][bbbb]

第三次          [aaaa][bbbb][cccc]

第四次          [aaaa][bbbb][cccc][dddd]

达到阈值        └──────── 合并发送 ────────┘
```

这里和第五课的缓冲机制有一定联系，但用途有所区别。

| 机制              | 主要作用               |
| ----------------- | ---------------------- |
| `proxy_buffers`   | 缓解上下游速度不匹配   |
| `postpone_output` | 减少细碎的输出操作     |
| TCP 发送缓冲区    | 管理内核中的待发送数据 |

它们分别作用于不同阶段。

------

# 八、flush 与 last_buf 的区别

前面第五课我们已经接触过 `ngx_buf_t`。

除了 `start`、`pos`、`last`、`end` 等指针外，它还包含一些非常重要的标志位。

```
struct Buffer
{
    char* start;
    char* pos;
    char* last;
    char* end;

    bool flush;
    bool last_buf;
};
```

这里的 `last` 指针和 `last_buf` 标志位是两个不同的概念。

| 字段       | 含义                               |
| ---------- | ---------------------------------- |
| `last`     | 当前缓冲区有效数据的结束位置       |
| `flush`    | 尽快将当前积压数据向下游输出       |
| `last_buf` | 当前主请求响应正文的最后一个缓冲区 |

## 8.1 flush

例如 ChatGPT 的流式响应。

```
第一批    你好
第二批    我是
第三批    ChatGPT
```

如果数据一直达不到 `postpone_output` 的阈值，用户可能迟迟看不到内容。

所以可以设置：

```
buf.flush = true;
buf.last_buf = false;
```

要求过滤器尽快输出当前数据，后续依然可以继续发送。

当然，如果 Socket 当前不可写，仍然需要等待网络可写事件。

## 8.2 last_buf

当整个响应正文全部结束时：

```
buf.last_buf = true;
```

Chunked Filter 就能够据此生成最后的结束块。

```
0\r\n\r\n
```

完整过程如下。

```
第一批数据
"你好"
flush = true
last_buf = false
       ↓
   尽快发送

第二批数据
"我是"
flush = true
last_buf = false
       ↓
   尽快发送

第三批数据
"ChatGPT"
flush = false
last_buf = true
       ↓
   发送剩余数据
   生成结束标记
```

记住这两句话就可以了。

- **flush 表示现在就尽量发出去，后面还有数据。**
- **last_buf 表示整个响应正文已经结束。**

------

# 九、阅读我们本地的 C++ 实验代码

进入 [day-020-response-filter-chain/code](D:/my_project/ArchDesign/step2/week-03-nginx/day-020-response-filter-chain/code)。

建议按照以下顺序阅读。

| 文件                                                         | 主要内容                     |
| ------------------------------------------------------------ | ---------------------------- |
| [filter_types.hpp](D:/my_project/ArchDesign/step2/week-03-nginx/day-020-response-filter-chain/code/filter_types.hpp) | 请求对象、过滤器接口、责任链 |
| [builtin_filters.hpp](D:/my_project/ArchDesign/step2/week-03-nginx/day-020-response-filter-chain/code/builtin_filters.hpp) | 各过滤器的创建接口           |
| [builtin_filters.cpp](D:/my_project/ArchDesign/step2/week-03-nginx/day-020-response-filter-chain/code/builtin_filters.cpp) | 各过滤器的具体实现           |
| [filter_scenarios.cpp](D:/my_project/ArchDesign/step2/week-03-nginx/day-020-response-filter-chain/code/filter_scenarios.cpp) | 三组对照实验                 |
| [main.cpp](D:/my_project/ArchDesign/step2/week-03-nginx/day-020-response-filter-chain/code/main.cpp) | 程序入口                     |

## 9.1 FilterChain 的设计

重点阅读 [filter_types.hpp (line 54)](D:/my_project/ArchDesign/step2/week-03-nginx/day-020-response-filter-chain/code/filter_types.hpp#L54)。

```
class FilterChain {
public:
    using NextHeaderFn =
        std::function<bool(FilterRequest&)>;

    using NextBodyFn =
        std::function<bool(
            FilterRequest&,
            std::vector<BufChunk>
        )>;

    using HeaderFilterFn =
        std::function<bool(
            FilterRequest&,
            NextHeaderFn
        )>;

    using BodyFilterFn =
        std::function<bool(
            FilterRequest&,
            std::vector<BufChunk>,
            NextBodyFn
        )>;
};
```

这里使用了你之前学习过的 Modern C++ 知识。

- `std::function`
- Lambda
- 类型擦除
- `std::move`
- 回调函数
- 闭包捕获

每个模块包含两个回调。

```
struct ModuleEntry {
    std::string name;

    HeaderFilterFn header_fn;

    BodyFilterFn body_fn;
};
```

课程使用 `vector` 保存模块。

```
std::vector<ModuleEntry> entries_;
```

相比真实 NGINX 的静态函数指针链，这种方式更加方便我们动态调整顺序并观察实验结果。

------

## 9.2 next 回调是如何实现的？

我认为这是本节课 C++ 代码中最值得你仔细阅读的地方。

[filter_types.hpp 第 89 行 (line 89)](D:/my_project/ArchDesign/step2/week-03-nginx/day-020-response-filter-chain/code/filter_types.hpp#L89)。

```
bool invokeHeader(
    std::size_t idx,
    FilterRequest& req) const
{
    if (idx >= entries_.size())
    {
        return true;
    }

    const auto& e = entries_[idx];

    NextHeaderFn next = [this, idx](FilterRequest& r)
    {
        return invokeHeader(idx + 1, r);
    };

    if (!e.header_fn)
    {
        return next(req);
    }

    return e.header_fn(req, next);
}
```

假设：

```
entries_[0] = SubFilter;
entries_[1] = GzipFilter;
entries_[2] = ChunkedFilter;
entries_[3] = TerminalFilter;
```

调用过程如下。

```
invokeHeader(0)
    │
    └── SubFilter(req, next)
            │
            └── next(req)
                  │
                  └── invokeHeader(1)
                         │
                         └── GzipFilter(req, next)
                                │
                                └── invokeHeader(2)
                                       │
                                       └── ChunkedFilter(...)
                                              │
                                              └── invokeHeader(3)
                                                     │
                                                     └── TerminalFilter
```

Lambda 中捕获的 `idx` 就决定了当前 Filter 的下一站。

因此，当前模块无须知道下一个模块究竟是 gzip、Chunked，还是其他功能模块。

它只需要调用：

```
return next(req);
```

这里的 `next` 在当前实验中会同步进入下一个过滤器，与第二课中等待事件后恢复执行的异步回调有所区别。

------

# 十、实际运行实验

我已经在你的 WSL Ubuntu 环境中重新编译并运行了本节课的项目。

**三组 CTest 测试全部通过。**

## 10.1 实验一：交换文本替换与 Chunked 的顺序

实际运行结果：

| 执行顺序           | Content-Length | Chunked | 结果                     |
| ------------------ | -------------- | ------- | ------------------------ |
| Sub → Chunked      | -1             | 开启    | 正常解码                 |
| Chunked → Sub      | -1             | 未开启  | 没有定长，也没有分块编码 |
| 强制 Chunked → Sub | -1             | 开启    | 分块长度错误，解码失败   |

第二种情况需要进一步说明。

对于支持正文的普通 HTTP/1.1 响应，如果既没有长度也没有分块编码，客户端通常只能依靠连接关闭来确定响应结束，这会影响连接复用。

我额外打印了第一种情况下的实际输出字节。

```
HTTP/1.1 200 OK\r\n
Transfer-Encoding: chunked\r\n
\r\n
1b\r\n
hello cdn.example.com world\r\n
0\r\n
\r\n
```

可以看到，替换后的正文长度正好是 `0x1b`，也就是 27 字节。

------

## 10.2 实验二：交换文本替换与压缩顺序

| 执行顺序                 | 解压后的结果                |
| ------------------------ | --------------------------- |
| Sub → Compress → Chunked | `AAAAAcdn.example.comBBBBB` |
| Compress → Sub → Chunked | `AAAAAHOSTBBBBB`            |

两种顺序都能正常完成解码。

但是第二种顺序的文本替换没有生效。

这说明过滤器顺序不仅关系到程序能否运行，还关系到业务语义是否正确。

------

## 10.3 实验三：合并写出

配置：

```
postpone_output = 24;
```

连续输入五组数据。

```
"aaaa"
"bbbb"
"cccc"
"dddd"
"eeee"
```

经过 Chunked 编码后，每组数据实际占用 9 字节。

```
4\r\n    3 字节
aaaa     4 字节
\r\n     2 字节
```

那么我们手动推导一次。

| 输入 | 累计待发送字节 | 操作                 |
| ---- | -------------- | -------------------- |
| aaaa | 9              | 等待                 |
| bbbb | 18             | 等待                 |
| cccc | 27             | 达到阈值，第一次写出 |
| dddd | 9              | 等待                 |
| eeee | 23，包含结束块 | last_buf，第二次写出 |

实际运行结果：

```
write_calls = 2
terminators = 1
decoded = "aaaabbbbccccddddeeee"
```

与推导完全一致。

这里的 `write_calls` 是教学程序模拟的写出次数，实验没有执行真实的网络 `send()`。

------

# 十一、一个容易被忽略的流式处理问题

我在阅读课程代码的时候，又发现了一个非常值得思考的问题。

我们当前的文本替换模块实现如下。

[makeSubReplaceFilterModule() (line 123)](D:/my_project/ArchDesign/step2/week-03-nginx/day-020-response-filter-chain/code/builtin_filters.cpp#L123)

```
for (auto& ch : chunks)
{
    ch.data = replaceAllText(
        ch.data,
        from,
        to
    );
}
```

假设我们需要替换：

```
HOST → cdn.example.com
```

如果一次收到完整数据：

```
hello HOST world
```

当然没有问题。

但是 TCP 是一个字节流协议。

它完全可能分两次收到数据。

```
第一次 recv()

hello HO

第二次 recv()

ST world
```

此时分别查找：

```
"hello HO".find("HOST");

"ST world".find("HOST");
```

两次都会查找失败。

我专门用现有课程代码增加了一次临时对照实验，实际结果如下。

| 输入方式                 | 客户端最终解码结果            |
| ------------------------ | ----------------------------- |
| 一次输入完整正文         | `hello cdn.example.com world` |
| 在 HO 和 ST 之间拆分输入 | `hello HOST world`            |

这说明我们的教学模型还没有实现跨缓冲区的字符串匹配。

真实 NGINX 已经考虑到了这个问题。

在 [ngx_http_sub_filter_module.c](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/modules/ngx_http_sub_filter_module.c#L231) 中，它维护了：

```
ctx->saved;

ctx->looked;
```

并且会根据最大匹配模式的长度，预留 `max_match_len - 1` 字节的相关缓冲空间，用来处理跨块匹配。

对于 `HOST` 这个长度为 4 的字符串，我们只需考虑最多保留前一个数据块末尾的 3 个潜在匹配字节。

例如：

```
第一次收到

hello HO
      └┘
     暂存 HO

可以先输出
hello 

第二次收到

ST world

拼接暂存状态

HO + ST world
      ↓
HOST world
      ↓
cdn.example.com world
```

这样就可以完成跨缓冲区匹配。

这也是为什么前面强调，每个请求都需要拥有独立的过滤器上下文。

对于流式处理，仅仅拥有一个处理函数通常还不够，还需要保存上一次处理尚未完成的状态。

------

# 十二、第二课的 Phase Engine 和第六课的 Filter Chain 有什么区别？

你在第二课学习 Handler 注册机制的时候，曾经提到它很像链地址法。

现在又遇到了过滤器链，我们可以将两者放在一起比较。

| 对比项               | Phase Engine              | Filter Chain         |
| -------------------- | ------------------------- | -------------------- |
| 主要职责             | 组织请求处理流程          | 加工响应数据         |
| 处理对象             | HTTP 请求及处理状态       | 响应头、响应正文     |
| 组织形式             | 阶段数组与 Handler        | 函数指针调用链       |
| 流程控制             | Checker 和 Handler 返回值 | Filter 自行调用 next |
| 是否可以跳过后续处理 | 可以                      | 可以                 |
| 是否需要保存上下文   | 需要                      | 需要                 |
| 典型功能             | 鉴权、重写、访问控制      | 压缩、替换、分块编码 |

可以这样理解整个 NGINX 的工作流程。

```
                 Client
                    │
                    ▼
              接收 HTTP 请求
                    │
                    ▼
          ┌───────────────────┐
          │   Phase Engine    │
          │                   │
          │   Rewrite         │
          │   Access          │
          │   Content         │
          └─────────┬─────────┘
                    │
                    ▼
                Upstream
                    │
                    ▼
                 Backend
                    │
                 返回响应
                    │
                    ▼
           Header Filter Chain
                    │
                    ▼
              Event Pipe
             缓冲与背压
                    │
                    ▼
            Body Filter Chain
                    │
                    ▼
               Write Filter
                    │
                    ▼
                  Client
```

这里画的是常规缓冲反向代理的简化路径。

至此，NGINX 前六节课的知识已经能够串联起来了。

------

# 十三、本节课总结

我希望你重点掌握以下五个知识点。

1. **责任链模式**
   通过函数指针和头插法实现模块之间的解耦。
2. **响应头与响应体分离**
   Header Filter 提前确定响应的协议属性，Body Filter 持续处理流式数据。
3. **过滤器顺序存在严格依赖**
   明文替换 → 压缩 → 分块编码 → 输出。
4. **流式处理必须考虑数据跨块问题**
   需要保存部分匹配状态、压缩上下文、发送偏移量等信息。
5. **区分刷新与结束**
   `flush` 控制输出时机，`last_buf` 标识正文结束。

------

最后，给你留一个结合你们 Windows 补丁下载项目的架构问题。

你们项目中存在这样的配置。

```
slice 10m;

proxy_set_header Range $slice_range;

proxy_cache_valid 206 30d;
```

假设客户端现在要求下载某个补丁的第 1000 到 1999 字节。

```
Range: bytes=1000-1999
```

与此同时，NGINX 又开启了 gzip 压缩。

那么你认为：

**Range Filter 应该放在 Gzip Filter 之前还是之后？**

因为原始文件的第 1000 到 1999 字节，与 gzip 压缩后文件的第 1000 到 1999 字节，代表的内容完全不同。

进一步思考，假如你需要支持 Windows 补丁的断点续传、文件哈希校验以及分片缓存，你会如何设计这几个过滤器之间的关系？

这个问题能够将今天学习的过滤器顺序、HTTP 协议语义以及你们实际的工程需求结合起来。