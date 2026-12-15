---
day: "20"
week: 3
delivered_on: "2026-12-15"
title: "响应过滤器链"
tool: "NGINX release-1.28.0"
source:
  - "src/http/ngx_http_core_module.h: ngx_http_clear_content_length"
  - "src/http/ngx_http_header_filter_module.c: ngx_http_header_filter_init, ngx_http_header_filter"
  - "src/http/ngx_http_write_filter_module.c: ngx_http_write_filter_init, ngx_http_write_filter"
  - "src/http/modules/ngx_http_chunked_filter_module.c: ngx_http_chunked_header_filter, ngx_http_chunked_body_filter"
  - "src/http/modules/ngx_http_gzip_filter_module.c: ngx_http_gzip_header_filter, ngx_http_gzip_body_filter"
patterns:
  - "用双条并行的单链表（Header Filter + Body Filter）串联编译期静态中间件拓扑"
  - "改写响应体长度的过滤器必须在头部阶段清掉 Content-Length，把分帧权交给下游 Chunked"
  - "文本替换（明文改写）必须在压缩（gzip/RLE）之前、压缩必须在 Chunked 分帧之前"
  - "区分 flush（立刻逼出缓冲但不结束响应）与 last_buf（全流唯一 0\\r\\n\\r\\n 终结标记）"
prerequisites:
  - "Week 03 导读"
  - "Day 16 HTTP phase 与请求恢复"
  - "Day 19 缓冲、临时文件与慢客户端"
estimated_minutes: 105
primary_language: "C++20"
environment: "Linux / WSL2"
---

# Day 20 · 响应过滤器链

> 上游响应一旦发出，先经历 `Header Filter Chain` 集体改写响应头再序列化写网，随后每一批数据块沿着 `Body Filter Chain` 依次变换并流向终点的 `Write Filter`：过滤器注册顺序绝对不能颠倒——改文本必须排在压缩之前，清掉 `Content-Length` 必须排在分块编码之前，否则要么头体长度自相矛盾，要么拿替换去匹配密文甚至把 HTTP chunk 长度字段直接改坏。

## 0. 工程问题与运行前预测

很多网关开发者给响应加上“内容替换 + 动态压缩 + 分块传输 + 小包合并写出”四段逻辑后，只要插件装配顺序稍有错位，线上立刻出现三类诡异事故：

1. **头体协商脱节**：上游原本带着 `Content-Length: 16` 吐出数据，`SubReplace` 把 `"HOST"` 换成了 `"cdn.example.com"`，但如果 `Chunked` 跑在 `SubReplace` 之前读取了旧的 `Content-Length: 16`（或者 `SubReplace` 忘了调用 `clearContentLength()`），最终客户端要么收到 `Transfer-Encoding` 与字节数对不上的残帧，要么一直卡到超时；
2. **对密文做字符串替换**：把压缩中间件放在替换中间件之前，原本的 `"HOST"` 在压缩字节里早被编码拆散，替换规则全部静默失效；
3. **小碎片响应频繁 syscall 或提前伪终结**：每 4 字节调一次 `send()` 造成大量小包，或者误把 `flush=true` 当成响应结束提前发出了 `"0\r\n\r\n"` 截断后续正文。

今天通过可对比多种注册顺序的 C++20 过滤器链实验，**比较两种过滤顺序对响应头和数据块的影响**，回答四个问题：

1. 为什么在 NGINX 里通过 `pushFront`（头插法）注册过滤器，`header_filter` / `write_filter` 必须最先挂载却最后执行？
2. `SubReplace -> Chunked -> Terminal`（Order A）与 `Chunked -> SubReplace -> Terminal`（Order B）在响应头和线上字节流上分别会打出什么结果？
3. `SubReplace -> Compress -> Chunked` 与 `Compress -> SubReplace -> Chunked` 的最终解码明文为什么截然不同？
4. 终端 `WriteFilter` 里的 `postpone_output`、`flush` 与 `last_buf` 分别控制了什么行为？

### 运行前预测

- **预测 1（Order A vs Order B 的头/块分水岭）**：Order A 中 `SubReplace` 先清零 `content_length_n = -1`，后续 `Chunked` 侦测到无长度便加上 `Transfer-Encoding: chunked` 并在体部阶段正常按十六进制打包替换后的 `"hello cdn.example.com world"`；而 Order B1 中 `Chunked` 看到的是未清零的 `16`，于是跳过加 `Transfer-Encoding`，紧接着 `SubReplace` 清掉长度，导致线上既没有 `Content-Length` 也没有 `chunked`！若在 B2 强行开启 `Chunked` 再改写字节，`10\r\nhello HOST world\r\n` 被改长后十六进制长度头直接报错。
- **预测 2（明文替换 vs 压缩顺序）**：Order A（`Sub -> Compress -> Chunked`）解压后恢复 `"AAAAAcdn.example.comBBBBB"`；Order B（`Compress -> Sub -> Chunked`）压缩后的 `RLE1:` 字节中每个字母前都有计数字节，`"HOST"` 完全不被替换，解压后仍是原始 `"AAAAAHOSTBBBBB"`。
- **预测 3（攒批、`flush` 与 `last_buf`）**：`postpone_output=24` 时连续 5 次 4 字节（加 chunk 帧各 9 字节）合并成仅仅 `2` 次写出且只有末尾 `1` 个 `0\r\n\r\n`；开启 `flush=true` 会立刻触发 `write_calls=1` 但绝不提前输出 `0\r\n\r\n`；而关闭 `clear_content_length` 后，头写 `3` 字节、实发体 `12` 字节直接出现长度矛盾。

## 1. 架构设计：头插反向拓扑与头/体双重流水线

NGINX 各模块在编译期按模块表顺序执行“压栈式头插”（`ngx_http_next_* = ngx_http_top_*; ngx_http_top_* = my_filter;`），因而**先初始化的终端 `header_filter` 与 `write_filter` 沉在链尾，后初始化的改写与压缩过滤器浮在链首**：

```mermaid
flowchart LR
    subgraph OrderA["Order A · 正确顺序（替换 -> 压缩 -> 分块 -> 终端）"]
        A1[SubReplace<br/>清空 Content-Length / 改明文] --> A2[RleCompress<br/>设 Content-Encoding / 压缩]
        A2 --> A3[Chunked<br/>补 Transfer-Encoding / hex分块]
        A3 --> A4[HeaderSerialize & WriteFilter<br/>按 postpone 攒批写出]
    end
    subgraph OrderB["Order B · 错误顺序（先分块或先压缩）"]
        B1[Chunked<br/>见旧 CL 跳过 chunked 或提前封帧] --> B2[SubReplace<br/>事后清 CL 或破坏 chunk 长度]
        B2 --> B3[Terminal 写出失配/破损流]
    end
```

各节点与标志位职责边界：

| 节点 / 标志 | 作用阶段 | 必须满足的前置依赖 | 对头或体产生的影响 |
|---|---|---|---|
| `SubReplaceFilter` | Header + Body | 在任何加密/压缩/分块过滤器**之前**执行 | Header 调用 `clearContentLength()`；Body 替换所有命中子串 |
| `RleCompressFilter` | Header + Body | 明文内容变换完毕**之后**、分块传输**之前** | Header 清长度并设 `Content-Encoding: x-rle`；Body 执行游程压缩编码 |
| `ChunkedFilter` | Header + Body | 所有会改动正文长度的过滤器都已完成 Header/Body 阶段 | Header 仅在 `content_length_n < 0` 时设 `Transfer-Encoding: chunked`；Body 遇 `last_buf` 才写 `0\r\n\r\n` |
| `HeaderSerialize & Write` | 整条链终点 | 前面所有 Header/Body 过滤器回调都已收敛 | Header 固化线框报头；Body 按 `postpone_output`、`flush`、`last_buf` 决定何时落口 |

## 2. 上游 NGINX 源码走读（`release-1.28.0`）

对应实现分布于以下五个核心文件：

1. **长度失效宏**：[`src/http/ngx_http_core_module.h`](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_core_module.h)
   - `ngx_http_clear_content_length(r)` 同时将数字字段 `r->headers_out.content_length_n = -1` 并把关联头部节点 `hash = 0`、`content_length = NULL`，使得无论是修改体积的模块还是后续的 `chunked` 过滤器都能读到“长度已失效”。
2. **链尾锚点（头部序列化与底层写出）**：[`src/http/ngx_http_header_filter_module.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_header_filter_module.c) 与 [`src/http/ngx_http_write_filter_module.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_write_filter_module.c)
   - 在 NGINX 自动生成的 `ngx_modules.c` 模块数组里，`ngx_http_write_filter_module` 与 `ngx_http_header_filter_module` 排最前注册（从而位于链最尾），把所有头字段序列化成连续 buffer，并用 `postpone_output` 阈值与 `last_buf`/`flush` 标记决定何时调 `c->send_chain()` 避免产生大量小包 syscall。
3. **分块与压缩顺序协调**：[`src/http/modules/ngx_http_chunked_filter_module.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/modules/ngx_http_chunked_filter_module.c) 与 [`src/http/modules/ngx_http_gzip_filter_module.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/modules/ngx_http_gzip_filter_module.c)
   - 模块链严格把 `ngx_http_sub_filter_module` / `ssi` 排在 `gzip` 上游，把 `gzip` 排在 `chunked` 上游：即“内容变换 -> 压缩 -> 传输分块 -> `write_filter`”。只有整条链走到真正触发 `last_buf = 1` 的最后一个缓冲块时，`chunked` 才追加 `0\r\n\r\n`。

### 同步核对上游符号的检索命令

```bash
rg -n "ngx_http_top_header_filter|ngx_http_header_filter\(" src/http/ngx_http_header_filter_module.c
rg -n "ngx_http_top_body_filter|ngx_http_write_filter\(" src/http/ngx_http_write_filter_module.c
rg -n "ngx_http_chunked_header_filter|ngx_http_chunked_body_filter|last_buf" \
  src/http/modules/ngx_http_chunked_filter_module.c
rg -n "ngx_http_clear_content_length" src/http/ngx_http_core_module.h src/http/modules/ngx_http_gzip_filter_module.c
```

### 可迁移的 5 项工程手法

1. **把“头决定”和“体变换”绑定进同一对 Filter 注册**：每个改变长度的响应模块都自带 `header_fn` 和 `body_fn`，不在业务源头硬编码是否需要 chunked。
2. **用“负值长度哨兵 (`content_length_n = -1`)”协调协议层切换**：任何中间件发现长度已无法预知时只需清零哨兵，让最靠近网络层的 `chunked` 模块做唯一决策，避免多次拼接互相覆盖头。
3. **明文变化 -> 编码压缩 -> 传输封帧不可逆拓扑**：这三条分层边界同样适用于现代 gRPC / HTTP/2 / HTTP/3 中间件管线设计。
4. **把 `flush` 和 `last_buf` 当成正交信号**：流式 SSE 可以每个小片段带 `flush=true` 让 `write_filter` 立刻出网，但绝对保持 `last_buf=false` 防止封口终结帧。
5. **用 `postpone_output` 做零锁零定时器的写合并**：只需累加待发长度直到越过阈值，即可把多次零碎生成压成单次大包发送。

### 不适用边界（反例）

- **在内存受限设备上做大文件静态零拷贝发送 (`sendfile`)**：一旦请求流经需要改写字节内容的 `Body Filter`（如压缩、替换），内核无法直接对未读入用户态的页缓存生效，只能关闭 `sendfile` 并先读入用户态内存缓冲，代价显著升高。
- **需要在同一段流式传输期间根据正文半路内容临时回改响应头的逻辑**：HTTP/1.1 的响应头必须在首个字节正文物化前全部吐出，因此所有过滤器必须在 `header_fn` 阶段就决定完最终头字段（这也是 NGINX 为什么先跑整条 `header_filter` 链，再跑 `body_filter` 链）。

## 3. 故障定位表与 PR 评审练习

### 第一断点定位表

| 故障现象 | 第一断点检查点 | 常见根因 | 修复方向 |
|---|---|---|---|
| 客户端报错 `Invalid Chunked Encoding` 或浏览器报 `ERR_INCOMPLETE_CHUNKED_ENCODING` | `ChunkedFilter` 与上下游排序 | 把字符串替换放到了 `Chunked` 下游导致把 `<hex>\r\n` 里的数据改宽改窄，或分块中间误设了 `last_buf` | 确保全部正文改写/压缩全在 `Chunked` 上游完成，且仅最后一块置 `last_buf = true` |
| 开启字符替换后既无 `Content-Length` 也无 `Transfer-Encoding: chunked` | `FilterChain` 初始化顺序 | `ChunkedFilter` 在 `SubReplaceFilter` 之前运行 Header 链，看到的是未清空的旧 `content_length_n` | 确保清长度模块（替换/压缩）先于 `Chunked` 执行 |
| 内容明明有 `"HOST"`，但开启压缩后规则一条都没替掉 | `RleCompressFilter` 与 `SubReplaceFilter` 顺序 | 先压成密文或紧凑编码再做明文子串匹配 | 用 `pushFront`（头插）时后压入改写插件，或 `appendBack` 时先装替换再装压缩 |
| 客户端在短连接上读取最后截断，或者提示 `Content-Length` 多出未收到字节 | `SubReplaceFilter` 的 `header_fn` | 修改了正文却遗忘 `req.clearContentLength()` | 任何非等长正文变换必须在 Header 阶段调用 `clearContentLength()` |

### PR 变更评审练习

假设同事在写一个“尾部版权追加”自定义过滤器时这样登记：

```cpp
// 注册模块顺序（先 appendBack 终端，再把其它挂到前面）：
chain.pushFront(term.name, term.header_fn, term.body_fn);
chain.pushFront(sub.name, sub.header_fn, sub.body_fn);
chain.pushFront(chunked.name, chunked.header_fn, chunked.body_fn);
```

并且认为“只是换了个 `pushFront` 顺序而已不影响”。请直接指出这段顺序会如何炸掉：
- **评审结论（Must Request Changes）**：使用头插法（`pushFront`）时**最后插入者最先执行**。上述写法实际跑出的顺序是 **`Chunked -> Sub -> Terminal`**！`Chunked` 的 `header_fn` 先看到的是上游未清零的正数 `Content-Length` 而不启用分块传输，接着 `Sub` 清掉长度，导致线上响应变成既没有 `Content-Length` 也没有 `Transfer-Encoding: chunked` 的半残报文（甚至若强行分块还会被后面的 `Sub` 改坏块长度）。正确头插注册法应按 `Terminal -> Chunked -> Compress -> Sub` 从底向上插入。

## 4. C++20 实验与实时验证

实验源码位于 [code/](code/)，零第三方库依赖：

- [CMakeLists.txt](code/CMakeLists.txt)：Linux/POSIX 构建配置与 3 组 CTest 验证；
- [filter_types.hpp](code/filter_types.hpp)：`BufChunk`（含 `flush`/`last_buf`）、`FilterRequest`（`content_length_n` 与 `clearContentLength`）、支持 `pushFront` 与 `appendBack` 的 `FilterChain`；
- [builtin_filters.hpp](code/builtin_filters.hpp) / [builtin_filters.cpp](code/builtin_filters.cpp)：`HeaderSerialize & Write`（`postpone_output`）、`ChunkedFilter`、`SubReplaceFilter`、`RleCompressFilter` 及线框分块/压缩可逆校验函数；
- [filter_scenarios.hpp](code/filter_scenarios.hpp) / [filter_scenarios.cpp](code/filter_scenarios.cpp) / [main.cpp](code/main.cpp)：三组过滤器顺序对比与控制信号实验。

### 在 Linux 或 WSL2 构建并运行测试

```bash
(
  set -euo pipefail
  build=$(mktemp -d /tmp/day020-build-XXXXXX)
  trap 'rm -rf -- "$build"' EXIT
  cmake -S step2/week-03-nginx/day-020-response-filter-chain/code -B "$build"
  cmake --build "$build" --parallel 4
  (cd "$build" && ctest --output-on-failure -V)
)
```

### 实测输出（WSL2 Ubuntu 20.04 / Linux 6.6.87 / GCC 9.4.0 / CMake 3.16.3）

在 WSL2 Ubuntu 20.04（`g++ 9.4.0`、`cmake 3.16.3`、`-Wall -Wextra`）下零警告编过并运行全部 3 项 CTest，实测输出如下：

```text
1: === Scenario 1: order_header_and_chunked ===
1: [Order A: Sub -> Chunked] cl=-1 chunked=1 te=chunked wire_decode_ok=1 body="hello cdn.example.com world"
1: [Order B1: Chunked -> Sub] cl=-1 chunked=0 te="" has_cl_on_wire=0
1: [Order B2: Forced Chunked -> Sub] chunked=1 wire_decode_ok=0
1: PASS: Scenario 1 verified filter order dictates header negotiation and valid chunk framing.
1/3 Test #1: day020_order_header_and_chunked ......   Passed    0.00 sec

2: === Scenario 2: order_transform_vs_compress ===
2: [Order A: Sub -> Compress -> Chunked] ce=x-rle te=chunked decode_ok=1 plain="AAAAAcdn.example.comBBBBB"
2: [Order B: Compress -> Sub -> Chunked] decode_ok=1 plain="AAAAAHOSTBBBBB"
2: PASS: Scenario 2 verified SubReplace must run BEFORE Compression filter.
2/3 Test #2: day020_order_transform_vs_compress ...   Passed    0.00 sec

3: === Scenario 3: flush_lastbuf_and_postpone ===
3: [postpone_output=24] write_calls=2 terminators=1 decoded="aaaabbbbccccddddeeee"
3: [flush vs last_buf] writes_after_flush=1 term_after_flush=0 term_at_end=1 decoded="p1p2"
3: [missing clear_cl] header_cl=3 actual_body_bytes=12
3: PASS: Scenario 3 verified postpone coalescing, flush vs last_buf, and clearContentLength guard.
3/3 Test #3: day020_flush_lastbuf_and_postpone ....   Passed    0.00 sec

100% tests passed, 0 tests failed out of 3
```

对照运行结果与运行前预测：
- **Scenario 1**：`Order A` 正确协商业已清零的 `Content-Length` 为 `Transfer-Encoding: chunked` 且解块通过（`wire_decode_ok=1`）；`Order B1` 丢掉了两个长度头（`te=""`、`has_cl_on_wire=0`），`Order B2` 强行先分块再改体直接让解块校验失败（`wire_decode_ok=0`）。
- **Scenario 2**：先替换后压缩解出 `"AAAAAcdn.example.comBBBBB"`；先压缩后替换只解回原样 `"AAAAAHOSTBBBBB"`。
- **Scenario 3**：5 次 `4B` 碎片经 `postpone_output=24` 攒批后仅耗 `2` 次写出且唯一 `1` 个 `0\r\n\r\n`；`flush=true` 当即写出 `1` 次却严格不吐终止帧（`term_after_flush=0`）；忘清长度使报头 `header_cl=3` 与实发 `actual_body_bytes=12` 彻底错位。

*(注：本实验已完整验证于 WSL2 Linux x86_64 环境，未在原生 macOS 或 Windows 下编译运行。)*

## 5. 迁移检查表

- **接口与生命周期**：每个模块是否同时绑定成对的 Header 与 Body 钩子，并在更改正文长度时第一行清零 `content_length_n`？
- **测试覆盖**：是否对照测过“置换顺序后的坏流（如 Chunked 在 Transform 前 / 压缩在子串替换前）”、“`flush` vs `last_buf`”和“漏清 `Content-Length` 检测”？
- **可观测性**：能否打印响应经历的 `filter_trace`、实发字节、写出系统调用次数与 `Transfer-Encoding`/`Content-Encoding` 协商结果？

## 6. 练习与自测

- **基础题**：打印 Scenario 1 中 Order A 与 Order B1 的 `req.filter_trace` 列表，结合 `pushFront` 插入代码核对为什么两者出现截然相反的头部顺序。
- **进阶题**：在 `builtin_filters.cpp` 新增一个 `HeaderInjectFilter`（用于给响应追加版本号 `X-Config-Version`），验证它只需要注册 `header_fn`（`body_fn = nullptr`）就能无缝透传体部过滤器链而不干扰 `postpone_output`。
- **挑战题**：参考 NGINX `ngx_http_range_filter_module.c` 的切片思路，实现一个处理 `Range: bytes=start-end` 的单段截取过滤器：思考它在链上应该放在 `RleCompressFilter` 之前还是之后？如果放在压缩之前并成功截取了连续区间，Header 阶段该保留或改写哪些长度与状态字段（`206 Partial Content`、`Content-Range`）？

<details>
<summary>自测题与答案（点击展开）</summary>

1. **为什么 NGINX 在加载模块时使用头插法（`ngx_http_top_*` 全局指针链表），而不是在每次发响应时动态遍历 vector？**
   > 每个模块只持有一个指向下一层的静态函数指针 `ngx_http_next_*`，调用时直接间接函数跳转到下一过滤器即可，没有堆分配、没有锁也没有循环下标开销；先挂载的两个基础收尾模块自然变成链表尾结点。
2. **如果在一条已经有 `Content-Length: 1024` 且未开启任何改写过滤器的静态响应里再挂载 `ChunkedFilter`，它应该做什么？**
   > 什么都不做直接透传！HTTP/1.1 明确规定只有未提供定长 `Content-Length` 的响应才需要走 `Transfer-Encoding: chunked`，两者不能同时挂在同一条报文头上（防止请求走私歧义）。
3. **`flush=true` 在哪类场景必不可少？为什么它绝对不能顺便产生 `0\r\n\r\n`？**
   > SSE 服务端事件推送或交互式流式响应要求每吐出一句话立刻穿出缓冲送达浏览器（否则 `postpone_output` 会把零散几个字节一直扣在内存里攒批）；但如果 `flush` 顺带吐了 `0\r\n\r\n`，HTTP 客户端就会认为整个流式响应已经完全结束而关闭连接。

</details>

## 7. 模式卡片与下节预告

- **模式名称**：Dual-Chain Ordered Response Filters（双链有序响应过滤器）
- **核心不变量**：`Transform -> Compress -> Framing -> Terminal` 拓扑不可逆；`clearContentLength` 是变长改造与分块协商的唯一协调契约；`flush != last_buf`。
- **下节预告 · Day 21（Week 03 周复盘）**：[可重载反向代理](../../ROADMAP.md#w3--nginx)——把本周 Day 15 到 Day 20 的六块核心拼图全部合进同一套多进程可重载反向代理实验，同时注入错误配置、鉴权拒接、挂死后端与慢下载客户端，完整验证两代 Worker、旧连接排空边界与资源零泄漏收口。
