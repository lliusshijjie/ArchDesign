---
day: "17"
week: 3
delivered_on: "2026-12-14"
title: "请求内存池与清理"
tool: "NGINX release-1.28.0"
source:
  - "src/core/ngx_palloc.h: ngx_pool_t, ngx_pool_data_t, ngx_pool_large_t, ngx_pool_cleanup_t"
  - "src/core/ngx_palloc.c: ngx_create_pool, ngx_palloc, ngx_pnalloc, ngx_palloc_small, ngx_palloc_block, ngx_palloc_large, ngx_pfree, ngx_pool_cleanup_add, ngx_reset_pool, ngx_destroy_pool"
  - "src/http/ngx_http_request.c: ngx_http_create_request, ngx_http_free_request"
patterns:
  - "把短生命周期请求里的碎片对象收口进单一 arena，请求结束一次性释放而非逐个 free"
  - "对齐分配 palloc 与紧凑分配 pnalloc 分离，并用 failed > 4 推动 current 跳过已满旧块"
  - "超大块独立挂载 large 链表并支持 pfree 提前归还及前 4 槽位复用"
  - "destroy 按 LIFO 先执行 cleanup 再销毁大块与小块，使清理回调仍能安全读取池内上下文"
prerequisites:
  - "Week 03 导读"
  - "Day 16 HTTP phase 与请求恢复"
estimated_minutes: 105
primary_language: "C++20"
environment: "Linux / WSL2"
---

# Day 17 · 请求内存池与清理

> 一条 HTTP 请求会制造几十个几字节到几十字节的 URI、Header、模块上下文与变量切片，还可能顺带打开临时文件、管道或后端连接；NGINX 通过与请求等寿命的 `ngx_pool_t` 统一托管内存与 `cleanup` 钩子：小块指针碰撞线性前移，大块单独挂载，任何正常结束或异常中止都在 `destroy` 时按 LIFO 顺序先回调 `cleanup`、再释放大块、最后整链归还小块。

## 0. 工程问题与运行前预测

长寿命网络服务如果在处理单条 HTTP 请求时直接依赖通用 `malloc`/`free` 并手写异常分支清理，上线后往往逃不开三类隐患：

1. **碎片化与遗漏释放路径**：解析请求头、正则捕获、上游 URI 拼接都各自分配几十个小对象，一旦某个鉴权拒绝或连接中途断开漏掉一处 `free`，几百万 QPS 下 RSS 缓慢爬升；
2. **只托内存不托外部资源**：打开的临时缓冲文件、管道 FD 或锁句柄若脱离请求池管理，502 提前返回时内存虽然没漏，FD 却很快撞破 `ulimit -n`；
3. **清理解序颠倒导致 Use-After-Free（UAF）**：如果在运行清理回调之前先把池里的上下文结构体释放掉，回调一读 `ctx->path` 就直接踩到已销毁内存。

今天通过自包含 C++20 `RequestPool` 实验，**跟踪短生命周期对象和外部资源的清理顺序**，回答四个问题：

1. 小块连续线性分配如何兼顾 CPU 对齐（`palloc`）和纯字节串紧凑打包（`pnalloc`）？前几块快满时 `current` 指针为什么不是每次失败立刻前进，而是等 `failed > 4`？
2. 超过页上限的大块分配 `pallocLarge` 如何跟踪？主动调 `pfree` 后为什么能复用前 4 个空槽位而不额外从池里吐元数据节点？
3. 为什么 `destroy()` 必须严格遵守 **Cleanup (LIFO) -> Large -> Small Chunks** 的三段顺序？
4. 看起来很省内存的 `reset()`（对应 `ngx_reset_pool`）为什么绝对不会执行 `cleanup` 链表，误用它托管有清理器的请求池会踩什么坑？

### 运行前预测

- **预测 1（对齐、`current` 推进与大块槽位复用）**：连续调 `pnalloc(3)` 与 `pnalloc(5)` 时地址差严格为 `3`（不浪费对齐填充），而 `palloc(17)` 保证地址 `% 16 == 0`；连续申请接近 `max_small_size_` 的块触发新块链接并让早期块失败超 `4` 次后，`current_` 指针向前推进；释放大块 `big1` 再申 `big3` 时 `slot_reuses == 1`。
- **预测 2（严格 LIFO 与池内上下文可读）**：依次注册 `1) 临时文件 FD/路径`、`2) 管道 FD`、`3) 池内分配的请求上下文` 三个清理钩子，调 `destroy()` 后执行顺序严格为 `#3 -> #2 -> #1`，`#3` 能完整读出池里写入的 URI，`#1/#2` 执行完毕后两个 FD 均关闭且临时文件消失。
- **预测 3（异常早退零泄漏 vs `reset()` 陷阱）**：模拟中途 `502` 直接 `destroy()`，临时文件与大块全部归零；而在复用池调用 `reset()` 时，大块立即释放、小块头尾重置且 `current == head`，但 `cleanup` 执行计数保持 `0`，直到最终 `destroy()` 才执行。

## 1. 架构设计：三层对象模型与 `destroy()` 阶段顺序

`RequestPool` 内部将生命周期相同的短寿命对象收拢成一条结构链：

```mermaid
flowchart TD
    P[RequestPool 实例] --> C[cleanup_ 头插 LIFO 链表]
    P --> L[large_ 堆外大块链表]
    P --> H["head_ / current_ 小块链 (BlockHeader + arena)"]

    D[调用 destroy] --> S1["1. 按 LIFO 遍历 cleanup_：关闭 FD / unlink / 读取池内 ctx"]
    S1 --> S2["2. 释放 large_ 链上的剩余堆外大块"]
    S2 --> S3["3. 整链释放 head_ 小块 arena"]
```

各组成部分的分配位置、边界阈值与清理时机如下：

| 成分 | 触发条件 | 存放位置 | 释放方式 | 核心不变量 |
|---|---|---|---|---|
| 小块对齐内存 `palloc()` | `size <= max_small_size_` | `current_` 起可容纳的 `BlockHeader` 尾部（16B 对齐） | 仅随整池 `destroy()` 或 `reset()` 整页归还 | 返回地址恒为 `kAlignment(16)` 整数倍，单对象无独立 `free` |
| 小块非对齐 `pnalloc()` | `size <= max_small_size_` | 直接接在 `p->last` 后，零填充字节 | 同上 | 用于字符数组/二进制拼接，紧邻分配差值等于前次申请长度 |
| 大块内存 `pallocLarge()` | `size > max_small_size_` | 独立堆外分配，元数据挂在 `large_`（优先复用前 4 个空槽） | 可调用 `pfree()` 提前归还，未归还的由 `reset()` / `destroy()` 兜底 | 元数据节点直接从池中小块划出，避免额外堆碎块 |
| 外部资源清理 `addCleanup()` | 请求打开 FD、文件、自定义外部句柄 | 头插至 `cleanup_` 单链表（上下文也可用 `addCleanupWithData` 放池里） | 仅由 `destroy()` 在内存块仍存活时按 LIFO 依次调用 | 绝不在释放池内小块后再回调 cleanup；`reset()` 不触发 cleanup |

## 2. 上游 NGINX 源码走读（`release-1.28.0`）

对照上游内存池实现与 HTTP 请求集成位置：

1. **内存池结构定义**：[`src/core/ngx_palloc.h`](https://github.com/nginx/nginx/blob/release-1.28.0/src/core/ngx_palloc.h)
   - 定义了 `ngx_pool_t`（主头含 `d`、`max`、`current`、`chain`、`large`、`cleanup`、`log`）、续接块 `ngx_pool_data_t`（`last`、`end`、`next`、`failed`）、大块节点 `ngx_pool_large_t` 以及清理句柄 `ngx_pool_cleanup_t`。
   - 需要注意一个小细节：在 NGINX 中 `max` 封顶取 `ngx_min(size - sizeof(ngx_pool_t), NGX_MAX_ALLOC_FROM_POOL)`（x86_64 4K 页下上限 `4095`），避免一次向单个 pool 塞入巨型连续小块把整页占满。
2. **核心分配、重置与销毁**：[`src/core/ngx_palloc.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/core/ngx_palloc.c)
   - `ngx_palloc_small()` 从 `pool->current` 开始顺序探测空闲空间，只要够就 `p->d.last = m + size` 完成分配。
   - 现有小块均放不下时进入 `ngx_palloc_block()`：申请新块挂在链尾，同时顺着 `current` 给每个跳过的旧块记 `p->d.failed++`；当某个旧块失败次数大于 `4` 时把 `current` 往后推进（容忍最多 4 次小缝隙捡漏，防止后续大批量小对象还不断反复扫空掉的旧头节点）。
   - `ngx_palloc_large()` 只探测前 4 个 `large` 节点寻找 `l->alloc == NULL` 的复用槽位（平衡 O(1) 遍历与复用率），否则才 `ngx_palloc` 一个新节点头插到 `large` 链头。
   - `ngx_destroy_pool()` 严格分三步：**遍历 `cleanup` 执行回调 -> 逐个 `ngx_free` 掉 `large->alloc` -> 顺着 `d.next` 释放所有 pool chunk**。
3. **请求生命周期绑定**：[`src/http/ngx_http_request.c`](https://github.com/nginx/nginx/blob/release-1.28.0/src/http/ngx_http_request.c)
   - 创建请求时由 `ngx_http_create_request()` 调用 `ngx_create_pool()`（大小通常由 `request_pool_size` 指定），随后上游结构体 `r->upstream`、临时文件 FD 清理、子请求上下文全部分配在 `r->pool` 里。
   - 当请求正常写完响应、遇到 `502` 错误或者客户端中途关闭时，所有退场路线都会聚拢到 `ngx_http_free_request()` -> `ngx_destroy_pool(r->pool)`，确保不漏任何内存或 FD。

### 同步核对上游符号的检索命令

```bash
rg -n "ngx_create_pool|ngx_palloc|ngx_palloc_block|ngx_palloc_large|ngx_destroy_pool|ngx_reset_pool" \
  src/core/ngx_palloc.c
rg -n "ngx_http_create_request|ngx_http_free_request" src/http/ngx_http_request.c
```

### 可迁移的 5 项工程手法

1. **按请求作用域做 Arena 收口（Scoped Arena）**：把“请求生命周期内创建、请求结束同时作废”的碎块全部放进同一 pool，彻底消除业务代码里成百上千处零碎的 `free()`。
2. **启发式 `failed > 4` 推进 `current`**：既避免首次因大一点的对象就立刻永久废弃前面还剩 `100B` 的旧块，又避免链表拉长后每次小分配都 O(N) 从头空跑。
3. **热路径区分对齐/紧凑两种原语**：指针、结构体走对齐 `palloc`，变长字符串与字节片段走 `pnalloc` 消除字节空洞。
4. **“先回调 cleanup，再毁池内数据”两阶段析构**：让外部资源清理回调（关闭句柄、写最后一条清理日志）放心引用保存在池里的数据指针。
5. **用 `pfree` 给巨型瞬时缓冲区早退通道**：请求体/响应体临时缓冲通常远大于 `max`，处理完立刻 `pfree` 归还给 OS，并配合前 4 槽位复用避免 metadata 膨胀。

### 不适用边界（反例）

- **跨请求长期驻留、或者需要按单个元素随时释放的缓存/对象池**：Arena 模式下小块内存只有到整条请求结束时才会释放；如果往请求 pool 里持续塞入长期对象却只在内部不断申请新块而不归还，就会形成“请求级伪泄漏”。
- **对单对象析构顺序与 C++ RAII 强绑定的复杂非平凡对象**：`palloc` 只是裸字节切分（不会自动逐个调用非平凡 C++ 析构函数），因此存放含有 `std::string`/`std::vector` 成员的对象必须使用 placement new 并显式注册 cleanup，否则应优先放入平凡 POD/外部句柄结构体。

## 3. 故障定位表与 PR 评审练习

### 第一断点定位表

| 故障现象 | 第一断点检查点 | 常见根因 | 修复方向 |
|---|---|---|---|
| Cleanup 回调访问 `data->request_uri` 报 Valgrind/ASAN UAF | `RequestPool::destroy()` 阶段顺序 | 先释放了 `head_` 小块链，之后才遍历 `cleanup_` 调用回调 | 严格将 `cleanup_` 遍历放在所有释放 `large_` 与 `head_` 之前 |
| 反复处理多轮请求中只调了 `reset()`，最后进程句柄耗尽 (`EMFILE`) | `RequestPool::reset()` 与调用方 | 调用方误以为 `reset()` 等同于缩水版 `destroy()`，没注意到 `reset()` 刻意跳过 `cleanup_` 链表 | 只在确认池上没有未执行外部资源清理、或先显式排空外部句柄后再调 `reset()` |
| 大块请求缓冲屡屡在 `destroy()` 后仍触发堆增长 | `RequestPool::pallocLarge()` 与 `pfree()` | 没有在 `freeLargeChain()` 释放前检查提前 `pfree` 后留下的其它大块，或超 `max_small_size_` 的分支误走小块 | 确保 `> max_small_size_` 严格入 `large_`，且 `destroy()` 必须全链扫完 `large_` |
| 随着请求体内部分配增多，单次小分配 P99 越来越慢 | `RequestPool::pallocBlock()` 的 `current_` 更新 | 没维护 `failed` 计数器导致 `current_` 永远钉死在第一块（每次遍历整链） | 在跨越旧块失败超 4 次后前移 `current_` 指针 |

### PR 变更评审练习

假设同事为了“加速复用连接池”，提交了如下改造：

```cpp
void RequestPool::reset() {
    freeLargeChain();
    for (BlockHeader* b = head_; b != nullptr; b = b->next) {
        b->last = b->raw_base + sizeof(BlockHeader);
        b->failed = 0;
    }
    current_ = head_;
    // 注意：cleanup_ 链表保留不动，留待下次 destroy 时统一触发
}
```

如果在一次长连接上连续处理 10 个请求，每条请求都往这同一个 `pool` 里调 `addCleanupWithData(...)` 注册了上下文和 FD，并在请求结束只调 `pool.reset()`（最后断连才 `destroy()`），会发生什么灾难？
- **灾难分析**：
  1. `reset()` 把 `b->last` 拨回了块起始位置，而先前由 `addCleanupWithData` 分配在池里小块里的 `CleanupNode` 与 `TempFileResource` 原地变成了“自由可覆写内存”；
  2. 下一个请求的 `palloc()` 会立刻把新数据写覆到老 `CleanupNode` 上，直接破坏 `cleanup_` 链表结构导致链表成环或崩溃（真实 NGINX 中 `ngx_reset_pool` **也会**遇到同一问题——NGINX 是靠把“仅内存临时池”与“带 cleanup 的池”分开，或只在真正无 cleanup 的场景调 `ngx_reset_pool` 来规避！）。

## 4. C++20 实验与实时验证

实验源码位于 [code/](code/)，零第三方库依赖：

- [CMakeLists.txt](code/CMakeLists.txt)：Linux 平台检查与 3 个 CTest 测试用例；
- [request_pool.hpp](code/request_pool.hpp) / [request_pool.cpp](code/request_pool.cpp)：实现 16B 对齐 `palloc`、紧凑 `pnalloc`、`failed > 4` 推进 `current_`、`large_` 链及前 4 槽位复用、`pfree`、LIFO `cleanup`、以及 `reset()` / `destroy()`；
- [pool_resources.hpp](code/pool_resources.hpp) / [pool_resources.cpp](code/pool_resources.cpp)：把真实 OS `mkstemp` 临时文件、`pipe` 读端 FD 与池内请求上下文绑定为 `CleanupFn`；
- [pool_scenarios.hpp](code/pool_scenarios.hpp) / [pool_scenarios.cpp](code/pool_scenarios.cpp) / [main.cpp](code/main.cpp)：三组验收场景及 CLI 分派。

### 在 Linux 或 WSL2 构建并运行测试

```bash
(
  set -euo pipefail
  build=$(mktemp -d /tmp/day017-build-XXXXXX)
  trap 'rm -rf -- "$build"' EXIT
  cmake -S step2/week-03-nginx/day-017-request-memory-pool/code -B "$build"
  cmake --build "$build" --parallel 4
  (cd "$build" && ctest --output-on-failure -V)
)
```

### 实测输出（WSL2 Ubuntu 20.04 / Linux 6.6.87 / GCC 9.4.0 / CMake 3.16.3）

在 WSL2 Ubuntu 20.04（`g++ 9.4.0`、`cmake 3.16.3`、`-Wall -Wextra`）下零警告编过并运行全部 3 项 CTest，实测输出如下：

```text
1: === Scenario 1: small_large_and_current_advance ===
1: [align check] pnalloc delta=3 palloc mod16=0 max_small=216
1: [current advance] blocks=9 current_advances=4 current_moved=1
1: [large pool] large_allocs=3 freed_early=1 slot_reuses=1 active=2
1: [destroy] isAlive=0 large_active=0
1: PASS: Scenario 1 verified alignment, block chain current advance, and large slot reuse.
1/3 Test #1: day017_small_large_and_current_advance ...   Passed    0.00 sec

2: === Scenario 2: cleanup_lifo_and_fd_release ===
2: [before destroy] tmp_fd_open=1 pipe_fd_open=1 registered=3
2: [after destroy] tmp_fd_open=0 pipe_fd_open=0 temp_exists=0 executed=3
2:   order[0] = cleanup_3_poolctx:/api/v1/upload
2:   order[1] = cleanup_2_pipefd
2:   order[2] = cleanup_1_tempfile:/tmp/day017-pool-MxGdZW
2: PASS: Scenario 2 verified LIFO cleanup order, live pool context read, and FD/file release.
2/3 Test #2: day017_cleanup_lifo_and_fd_release .......   Passed    0.00 sec

3: === Scenario 3: early_abort_and_reset_pitfall ===
3: [early abort 502] fd_open=0 temp_exists=0 large_active=0 cleanups_ran=1
3: [after reset()] large_active=0 cleanups_ran=0 head_equals_current=1
3: [after final destroy()] cleanups_ran=1
3: PASS: Scenario 3 verified early abort cleanup and reset() vs destroy() semantics.
3/3 Test #3: day017_early_abort_and_reset_pitfall .....   Passed    0.00 sec

100% tests passed, 0 tests failed out of 3
```

对照运行结果与运行前预测：
- **Scenario 1**：`pnalloc` 连续字节差值为 `3`、`palloc` 地址满足 `mod16=0`；9 块扩张期间 `current_advances=4` 跳过已满老块；`pfree` 提前归还大块后下一次大块分配直接复用空槽位（`slot_reuses=1`）。
- **Scenario 2**：销毁前 `tmp_fd_open=1`、`pipe_fd_open=1`；调 `destroy()` 后严格逆序执行 `#3 -> #2 -> #1`，`#3` 成功读取仍在池中的 `/api/v1/upload`，`#2/#1` 完结后 FD 与 `/tmp` 临时文件均彻底清除。
- **Scenario 3**：502 早退触发 `destroy()` 即清零大块与 FD；`reset()` 归还大块并将 `current` 拉回 `head` 时 `cleanups_ran=0`，直到最终 `destroy()` 才执行唯一清理。

*(注：本实验已完整验证于 WSL2 Linux x86_64 环境，未在原生 macOS 或 Windows 下编译运行。)*

## 5. 迁移检查表

- **接口与生命周期**：是否把所有超过阈值的大对象走独立释放链表并支持提前 `pfree`？外部系统句柄（FD/锁/临时文件）是否都在申请瞬间立刻挂进 `addCleanup`？
- **测试覆盖**：是否用真实系统 FD（`fcntl(F_GETFD)`）与磁盘临时文件验证了早退销毁不泄漏，以及清理链严格的 LIFO 顺序？
- **可观测性**：能否从请求池监控看到 `block_count`、`current_advances`、`large_active` 与 `cleanup_registered - cleanup_executed` 差值？

## 6. 练习与自测

- **基础题**：在 Scenario 1 里把大块申请与 `pfree` 增加到连续 6 个节点、释放第 5 个后再申请第 7 个，观察为什么按“只查前 4 个节点”规则此时 `slot_reuses` 不会递增，从而理解遍历深度上限的取舍。
- **进阶题**：在 `RequestPool` 上封装一个 C++ 模板辅助方法 `template <typename T, typename... Args> T* makeScoped(Args&&... args)`：既从池里 `palloc(sizeof(T))` 构造 `T`，又自动为非平凡析构类型向 `cleanup_` 注册一条调用 `~T()` 的清理函数。
- **挑战题**：参考 NGINX 为上游连接、请求主体缓冲和静态日志分别设池的设计，在同一个客户端连接复用多条短请求的模拟循环里对比“只靠 `reset()` 清纯数据暂存池 + 每条请求独立销毁子池”与单一大池的内存峰值差异。

<details>
<summary>自测题与答案（点击展开）</summary>

1. **为什么 NGINX 在 `ngx_palloc_block()` 里不是只要某块放不下一次分配就把 `current` 永久推到下一块，而是要等到 `failed > 4`？**
   > 如果某块还剩 `180` 字节，此时来了一笔 `200` 字节申请导致它放不下而开新块；紧接着后面又来了若干 `32` 字节的小 Header 申请，如果 `current` 立刻移走，那剩余的 `180` 字节就永远变成内部碎片被浪费掉了。保留 4 次容错机会就能兼顾碎片复用和最坏遍历深度控制。
2. **为什么 `destroy()` 必须先跑 `cleanup` 链，再释放 `large_` 和 `head_`？**
   > 很多清理器（包括 `cleanupPoolContext` 或真实代理里的临时文件上下文）的 `data` 参数本身就是用 `palloc` 从当前内存池里割出来的；若先销毁池小块链，回调一读 `data` 就变成未定义行为（UAF）。
3. **如果真需要在极高吞吐连接上调 `ngx_reset_pool()` 避免频繁 `malloc` 池首块，该如何安全使用？**
   > 只在完全没有注册过任何 `cleanup` 钩子（或者先显式执行并清空全部外部资源回调）的“纯临时计算池”上调用 `reset()`；一旦池上挂载了带释放动作的外部句柄，宁可为请求创建子池按请求 `destroy()` 也不对带 cleanup 节点调用 `reset()`。

</details>

## 7. 模式卡片与下节预告

- **模式名称**：Scoped Request Arena with LIFO Cleanup（请求作用域内存池与后进先出资源清理）
- **核心不变量**：小块连续分配不单次释放；大块独立链表支持早退；销毁严格遵守 `LIFO Cleanup -> Large Blocks -> Small Chunks`。
- **下节预告 · Day 18**：[Upstream 连接和代理状态机](../../ROADMAP.md#w3--nginx)——把视野从单 Worker 内部推向后端代理边界，用真实本地 TCP socket 验证连接拒绝（`502` + `next_upstream` 故障转移）、读响应头超时（`504`）和“头已下发后发体超时”在哪个分层结束请求。
