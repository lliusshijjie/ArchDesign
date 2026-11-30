---
day: "21"
title: "周复盘：缓存架构的五个坑"
tool: "W3 Redis 专题复盘"
source:
  - "本课 code/src/cache_aside.cpp：cache-aside + 负缓存 + singleflight + 逻辑过期 + TTL jitter"
  - "Redis 官方文档：Client-side caching、Cache-aside、EXPIRE / eviction"
  - "Caffeine：LoadingCache / refreshAfterWrite / stampede protection"
  - "Go singleflight：同 key 并发回源合并"
  - "Day 15–20：rehash、过期淘汰、持久化、复制、Cluster、Streams"
patterns:
  - "Cache-Aside"
  - "负缓存 + Bloom filter"
  - "singleflight（同 key 回源合并）"
  - "逻辑过期 + stale-while-revalidate"
  - "TTL jitter"
  - "写后删缓存 + 版本/幂等"
prerequisites:
  - "Day 15–20 的 Redis 机制"
  - "缓存命中率、p99、回源放大、TTL 的基本概念"
estimated_minutes: 120
primary_language: "C++20"
secondary_language: "Rust"
---

# Day 21 · 周复盘：缓存架构的五个坑

> **一句话结论**：缓存不是「加一层 Redis 就快了」，而是**用一份可能过期的副本换延迟**；穿透、击穿、雪崩、热 key、一致性，本质上都是这份副本在「没有、同时过期、太热、与源不一致」时的失败模式。每个坑都要用「边界 + 降级 + 观测」兜底，而不是只加机器。

---

## 0. 本周回顾

W3 的七个核心单元：

| Day | 主题 | 一句话 | 和缓存的连接 |
|---|---|---|---|
| 15 | 渐进式 rehash | 大字典不能一次搬完 | 缓存集群扩容时，槽/字典也要渐进迁移 |
| 16 | 过期删除与淘汰 | 内存满了，谁该走 | TTL、LRU/LFU 是缓存命中率的上限 |
| 17 | RDB 与 AOF | 快照 + 日志 | 缓存宕机恢复、持久化取舍 |
| 18 | 主从复制 | PSYNC + backlog | 缓存高可用、读写分离 |
| 19 | Cluster | 槽 + MOVED/ASK | 热 key/大 key 在分片下的放大 |
| 20 | Streams | 组游标 + PEL | 缓存失效事件、异步刷新、CDC |
| 21 | 周复盘 | 五个坑 | 把前面的机制落到缓存架构 |

今天不引入新的 Redis 命令，而是回答：

1. **穿透**：查一个根本不存在的 key，为什么每次都打到 DB？
2. **击穿**：一个热 key 过期，为什么瞬间几百个请求同时回源？
3. **雪崩**：为什么大量 key 同时过期/缓存集群挂掉，DB 会被打死？
4. **热 key**：一个 key 的 QPS 超过单节点，加机器为什么没用？
5. **一致性**：为什么「更新 DB + 删除缓存」仍然会读到旧值？

---

## 0.5 先建立直觉

### 一句话直觉

> **缓存是前台手边的一张便签。**
>
> 客人问「订单 1001 的状态」，前台先看便签；有就秒回，没有就去后台档案室查，查完抄一张便签。便签会过期、会写错、会被一群人同时问同一张——五个坑就是这张便签在五种压力下的失效方式。

### 生活类比

| 缓存里的东西 | 生活里的东西 | 为什么像 |
|---|---|---|
| cache key | 便签上的查询条件 | 同一个问题对应同一张便签 |
| cache value | 便签上抄的答案 | 可能过期，也可能和档案室不一致 |
| TTL | 便签的保质期 | 到点不一定立刻撕，但逻辑上过期 |
| cache miss | 便签上没有 | 要去档案室（DB）查 |
| 穿透 | 问一个档案室也没有的编号 | 便签永远抄不出答案，每次都跑档案室 |
| 击穿 | 最热的那张便签刚被撕掉 | 一群人同时去档案室问同一个问题 |
| 雪崩 | 整面便签墙同时到期/前台停电 | 所有问题同时涌向档案室 |
| 热 key | 全店都在问同一个问题 | 一个前台忙死，其他前台闲着 |
| 一致性 | 档案室改了，便签还是旧的 | 客人读到旧答案 |
| singleflight | 第一个去档案室的人顺便帮大家带答案 | 同 key 只回源一次 |
| 负缓存 | 记一张「查无此单」的便签 | 挡住不存在的查询 |
| 逻辑过期 | 便签上写「可先用，后台去更新」 | 先返回旧值，避免尖刺 |

### 只需要记住三个词

1. **边界**：缓存能挡多少、挡不住时 DB 能承受多少；没有上限的缓存层等于没有护栏。
2. **降级**：DB 挂了/缓存挂了，返回旧值、默认值还是错误？必须显式选择。
3. **观测**：命中率、回源 QPS、回源 p99、最老 TTL、热 key 分布、缓存与 DB 的版本差。没有这些，五个坑都只能靠猜。

### 第一遍可以先跳过

- `singleflight` 的条件变量实现、`LruCache` 的链表细节；
- Bloom filter 的误判率公式；
- 「写后删缓存」的并发竞态证明；
- 本文第 6 节的 C++ 实现和基准代码。

第一遍只读：**0.5、1、2、3、5**，能画出 cache-aside 的读写路径，并能说出五个坑各自的第一道护栏，就够了。

### 一张图记住五个坑

```text
请求 -> cache
  ├─ 命中、值新鲜 -> 返回
  ├─ 命中、逻辑过期 -> 返回旧值 + 后台刷新（击穿/热 key）
  ├─ 未命中、key 不存在 -> 负缓存 / Bloom（穿透）
  ├─ 未命中、key 存在 -> 回源
  │     ├─ 同 key 并发 -> singleflight 合并（击穿）
  │     ├─ 大量 key 同时失效 -> TTL jitter + 降级（雪崩）
  │     └─ 单 key 过热 -> 本地缓存/拆 key/读副本（热 key）
  └─ 写路径 -> 更新 DB -> 删除 cache（一致性）
```

---

## 1. 设计背景：缓存到底在换什么

### 1.1 缓存不是免费的

缓存用「一份可能过期的副本」换「更低的延迟、更少的 DB 查询」。它引入的新问题：

- **空间**：副本占内存，必须淘汰；
- **时间**：副本会过期，必须刷新；
- **一致性**：DB 变了，副本可能还是旧的；
- **并发**：同一个 key 的 miss 可能同时发生；
- **热点**：少数 key 承担大部分流量；
- **故障**：缓存层自己也会挂。

所以缓存架构的核心不是「用 Redis」，而是：**命中率、回源放大倍数、过期分布、失效一致性、降级策略**。

### 1.2 Cache-Aside 的读写路径

读：

```text
value = cache.get(key)
if value != null:
    return value
value = db.get(key)
if value != null:
    cache.set(key, value, ttl)
else:
    cache.setNegative(key, shortTtl)
return value
```

写：

```text
db.set(key, value)
cache.delete(key)
```

为什么是「删缓存」而不是「更新缓存」？

- 更新缓存需要把 DB 的所有写路径都改一遍，容易漏；
- 并发写时，两个更新到达缓存的顺序可能和 DB 相反，缓存会被旧值覆盖；
- 删除是幂等的，下一次读会自然回填。

但「删」也不是银弹：删除失败、删除与并发读交错，仍会读到旧值。第 3.5 节专门讲。

### 1.3 五个坑的共同结构

| 坑 | 触发条件 | 直接后果 | 第一道护栏 |
|---|---|---|---|
| 穿透 | 查询不存在的 key | 每次都打 DB | 负缓存 / Bloom |
| 击穿 | 热 key 过期/被删 | 同 key 并发回源 | singleflight / 逻辑过期 |
| 雪崩 | 大量 key 同时过期/缓存故障 | DB 被打满 | TTL jitter / 高可用 / 降级 |
| 热 key | 单 key QPS 超过单节点 | 单节点/单 DB 打满 | 本地缓存 / 拆 key / 读副本 |
| 一致性 | DB 更新与缓存删除交错 | 读到旧值 | 版本/延迟双删/CDC |

它们不是独立的：热 key 过期会同时触发击穿和雪崩；缓存故障会同时触发穿透和雪崩；一致性做不好会让「命中率」变成「命中旧值率」。

### 1.4 关键约束

| 约束 | 具体表现 | 对设计的影响 |
|---|---|---|
| 延迟 | 缓存命中 p99 要远低于 DB | 本地缓存/多级缓存 |
| 吞吐 | 回源放大倍数 = miss QPS × 并发 | singleflight、批量回源 |
| 内存 | 缓存不能无限大 | LRU/LFU、TTL、容量规划 |
| 一致性 | DB 是 source of truth | 写后删、版本、CDC |
| 可用性 | 缓存/DB 都可能故障 | 降级、熔断、 stale |
| 热点 | 单 key 超过单节点 | 拆 key、读副本、本地缓存 |
| 观测 | 没有指标就无法调参 | 命中率、回源 QPS、p99、TTL 分布 |

### 1.5 三个真实失败场景

**场景 1：爬虫扫不存在的 ID。**

攻击者用随机 ID 查询，命中率 0%，每个请求都打 DB。加机器没用，因为缓存永远不命中。需要负缓存/Bloom/参数校验。

**场景 2：秒杀商品缓存过期。**

商品详情是热 key，TTL 到点后 500 个并发请求同时 miss，同时回源 DB；DB 连接池瞬间打满。需要 singleflight/逻辑过期/本地缓存。

**场景 3：凌晨批量预热同时过期。**

运营在 0 点批量写入 10 万个 key，TTL 都是 1 小时；1 点时同时过期，DB 被 10 万次回源打挂。需要 TTL jitter/分批预热/降级。

---

## 2. 架构与数据流

### 2.1 多级缓存

```mermaid
flowchart LR
    C[Client] --> L1[Local cache<br/>进程内 LRU]
    L1 -->|miss| L2[Redis Cluster<br/>共享缓存]
    L2 -->|miss| DB[(Database)]
    DB -->|回填| L2
    L2 -->|回填| L1
    L2 -.失效/删除.-> L1
```

- **L1 本地缓存**：最快，但多实例之间不一致；适合热 key、只读配置、短 TTL。
- **L2 Redis**：共享、容量大、可持久化/复制；适合大部分缓存。
- **DB**：source of truth；只在下游回源时访问。

### 2.2 读路径的护栏

```mermaid
flowchart TD
    A[GET key] --> B{L1 hit?}
    B -->|是| C[返回]
    B -->|否| D{L2 hit?}
    D -->|是| E[回填 L1，返回]
    D -->|否| F{Bloom says absent?}
    F -->|是| G[负缓存，返回 not found]
    F -->|否| H{singleflight<br/>同 key 在途?}
    H -->|是| I[等第一个结果]
    H -->|否| J[回源 DB]
    J --> K{found?}
    K -->|是| L[回填 L2/L1]
    K -->|否| M[负缓存]
    J -.失败.-> N[stale/默认值/错误]
```

### 2.3 写路径与失效

```mermaid
sequenceDiagram
    participant App
    participant DB
    participant Cache
    App->>DB: UPDATE
    DB-->>App: OK
    App->>Cache: DEL key
    Note over App,Cache: 删除失败？重试/消息队列/延迟双删
    App->>Cache: （可选）DEL key after delay
```

### 2.4 关键对象

| 对象 | 职责 | 生命周期 |
|---|---|---|
| `LruCache` | 本地有界缓存 + TTL | 进程级 |
| `CacheAside` | 读/写编排、负缓存、单飞、降级 | 进程级 |
| `SingleFlight` | 同 key 回源合并 | 一次回源 |
| `BloomFilter` | 挡住一定不存在的 key | 与数据集同步 |
| `Database` | source of truth + 延迟/故障注入 | 持久 |
| `CacheStats` | 命中/回源/负缓存/降级 | 进程级 |

### 2.5 五条不变量

1. **缓存未命中不等于数据不存在。** 必须回源或负缓存确认。
2. **同一个 key 的并发回源最多一个。** 否则击穿。
3. **TTL 不能全部相同。** 否则雪崩。
4. **写后必须让缓存失效。** 删失败要能补偿。
5. **DB 故障时必须有显式降级。** 返回 stale/默认值/错误，不能静默打满。

---

## 3. 五个坑，逐个拆

### 3.1 坑一：穿透（Penetration）

**现象**：查询不存在的 key，缓存永远 miss，每次都打 DB。

**为什么**：缓存只存「查到的值」，不存「查不到」这个事实。攻击者/爬虫用随机 ID，命中率 0。

**护栏**：

1. **参数校验**：ID 格式、范围、权限，先在入口挡掉明显非法请求；
2. **负缓存**：把「不存在」也缓存一小段时间（如 30–60s），value 用空/tombstone；
3. **Bloom filter**：写入时 add，查询时先问「可能存在吗」；说不存在就直接返回，不查 DB；
4. **限流/风控**：对同一 IP/用户的异常查询做限流。

**代价**：

- 负缓存会延迟「新数据出现」的可见性（最多 negative TTL）；
- Bloom 有假阳性（会多查一次 DB），但没有假阴性；删除 key 时 Bloom 不能删，需要重建/计数 Bloom；
- Bloom 必须和 DB 同步预热，否则会把存在的 key 误判为不存在。

本课代码：

```cpp
if (config_.use_bloom && !bloom_.might_contain(key)) {
    cache_.set(key, CacheEntry{"", now + negative_ttl, now, true});
    ++penetration_prevented_;
    return LookupResult{false, "", false, false};
}
```

### 3.2 坑二：击穿（Breakdown）

**现象**：一个热 key 过期/被删，瞬间 N 个并发请求同时 miss，同时回源 DB。

**为什么**：缓存过期是「所有请求同时看到 miss」；如果没有合并，N 个请求就是 N 次 DB 查询。

**护栏**：

1. **singleflight**：同 key 只允许一个请求回源，其他等结果；
2. **逻辑过期 + stale-while-revalidate**：值不设硬 TTL（或设很长），逻辑过期后先返回旧值，后台单飞刷新；
3. **互斥锁 + 双重检查**：回源前加 key 级锁，拿到锁后再查一次缓存；
4. **本地缓存**：热 key 在进程内再挡一层。

**代价**：

- singleflight 让等待者延迟变成「第一个请求的耗时」，第一个慢会拖慢所有人；
- 逻辑过期会返回旧值，业务要能接受短暂不一致；
- 锁要防死锁/超时，不能把整个缓存层串行化。

本课代码：

```cpp
auto value = flight_.do_call(key, [&] {
    ++db_loads_;
    return db_.get(key);
});
```

8 个并发 miss，DB 只查 1 次（测试 `singleflight`）。

### 3.3 坑三：雪崩（Avalanche）

**现象**：大量 key 同时过期，或缓存集群整体故障，所有请求同时涌向 DB。

**为什么**：

- 批量预热时 TTL 设成同一个值；
- 缓存节点重启/网络分区，一致性哈希失效；
- 热点时段叠加缓存故障。

**护栏**：

1. **TTL jitter**：在基础 TTL 上加随机抖动（如 ±10%），把过期时间摊开；
2. **分批预热/分批刷新**：不要同一秒写 10 万个 key；
3. **高可用**：Redis 主从/Cluster、多副本、故障转移；
4. **降级**：DB 限流、返回 stale/默认值、关闭非核心功能；
5. **本地缓存**：缓存集群故障时，L1 还能挡一部分。

**代价**：

- jitter 让 TTL 不可精确预测；
- 降级返回旧值/默认值，业务要能接受；
- 多级缓存增加一致性复杂度。

本课代码用 `jitter_ms` 在 `make_positive` 里生成 TTL：

```cpp
std::uniform_int_distribution<i64> jitter(0, jitter_ms);
const i64 ttl = config_.ttl_ms + jitter(rng_);
```

20 个 key 的过期时间被摊成 18 种（测试 `avalanche_jitter`）。

### 3.4 坑四：热 key（Hot Key）

**现象**：一个 key 的 QPS 超过单节点/单 DB 的承载能力；加机器后，这个 key 仍然落在一个节点。

**为什么**：

- 缓存按 key 哈希分片，热 key 只落一个槽/一个节点；
- 热点商品、热搜、明星微博、秒杀库存；
- 即使缓存命中，单节点网卡/CPU 也可能打满。

**护栏**：

1. **本地缓存**：热 key 在应用进程内再缓存一小段（毫秒~秒级），挡住绝大多数读；
2. **key 拆分/副本**：把 `hot:1` 复制成 `hot:1:0..N`，读时随机选一个；写时广播/版本收敛；
3. **读副本**：Redis 主从/Cluster 从库分担读；
4. **限流/排队**：对热 key 的写做单飞/队列，避免缓存击穿叠加；
5. **热点探测**：采样统计 key 的 QPS，自动提升到本地缓存。

**代价**：

- 本地缓存多实例不一致；
- 拆 key 让写变复杂（多副本更新、读修复）；
- 读副本有复制延迟。

本课代码没有实现热 key 拆分，只把它列为生产化缺口；文章要你知道「加机器不一定解决热 key」。

### 3.5 坑五：一致性（Consistency）

**现象**：DB 更新成功，缓存还是旧值；或者删缓存失败，旧值一直存在。

**经典 cache-aside 竞态**：

```text
T1 读: cache miss -> 读 DB 得到 old
T2 写: 更新 DB 为 new -> 删除 cache
T1 回填: cache.set(old)     // 旧值又回来了
```

结果：DB 是 new，缓存是 old，直到 TTL 过期。

**常见护栏**：

1. **先更新 DB，再删除缓存**（本课实现）；删除失败要重试/走消息队列；
2. **延迟双删**：更新 DB 后删一次，延迟几百毫秒再删一次，覆盖并发读回填；
3. **版本号/时间戳**：缓存 value 带版本，回填时比较版本，旧版本不覆盖新版本；
4. **CDC/binlog 驱动失效**：订阅 DB binlog，异步删缓存，避免业务代码漏删；
5. **短 TTL 兜底**：接受短暂不一致，用 TTL 收敛；
6. **读写分离/强一致读**：对一致性要求高的读直接走 DB 或主库。

**代价**：

- 延迟双删的延迟难调；
- 版本号需要业务改造；
- CDC 增加链路复杂度；
- 强一致读牺牲缓存收益。

本课代码只实现「写 DB + 删缓存」，并测试「写后读能拿到新值」；并发回填竞态没有在代码里模拟，文章把它列为边界。

### 3.6 五个坑的优先级

| 优先级 | 坑 | 先做什么 |
|---|---|---|
| P0 | 雪崩/缓存故障 | 高可用 + 降级 + 限流；这是「全站挂」 |
| P0 | 热 key | 本地缓存 + 热点探测；这是「单点挂」 |
| P1 | 击穿 | singleflight + 逻辑过期 |
| P1 | 一致性 | 写后删 + 重试/CDC |
| P2 | 穿透 | 参数校验 + 负缓存/Bloom |

顺序不是绝对的：如果业务是「查不存在 ID」为主，穿透就是 P0。

---

## 4. 关键设计技巧

### 技巧 1：负缓存 + Bloom，双保险

- **做法**：Bloom 挡「一定不存在」；负缓存挡「刚刚查过不存在」。
- **为什么有效**：Bloom 内存小、O(k)；负缓存能挡住重复查询。
- **代价**：Bloom 假阳性/不能删；负缓存延迟新数据可见。
- **适用边界**：读多写少、ID 空间可枚举；删除频繁的场景要慎重。

### 技巧 2：singleflight 合并同 key 回源

- **做法**：map<key, in-flight> + 条件变量；第一个请求回源，其他等结果。
- **为什么有效**：把 N 次回源压成 1 次；对热 key 过期尤其有效。
- **代价**：等待者被第一个请求的延迟绑架；第一个失败会传给所有等待者。
- **适用边界**：同 key 并发 miss；不同 key 的批量回源要用批量接口/管道。

### 技巧 3：逻辑过期 + stale-while-revalidate

- **做法**：value 带 `stale_at`；到点后先返回旧值，后台单飞刷新。
- **为什么有效**：避免「过期瞬间所有请求同时回源」；读路径永远快。
- **代价**：返回旧值；刷新失败要能继续服务/告警。
- **适用边界**：能接受短暂不一致的读；强一致读不能这么做。

### 技巧 4：TTL jitter

- **做法**：TTL = base + random(0, jitter)。
- **为什么有效**：把批量过期的尖峰摊成一段时间的缓坡。
- **代价**：TTL 不可精确预测；缓存命中率略降。
- **适用边界**：批量预热、批量写入、同一批 key 同时创建。

### 技巧 5：写后删 + 补偿

- **做法**：DB 更新成功后删缓存；删失败重试/发消息/延迟双删。
- **为什么有效**：删除幂等；下一次读自然回填。
- **代价**：并发回填竞态；删除失败需要补偿。
- **适用边界**：大多数 cache-aside；强一致场景要版本/CDC/直读 DB。

### 技巧 6：降级要有「返回值」

- **做法**：DB/缓存故障时，明确返回 stale、默认值、空列表还是错误。
- **为什么有效**：避免故障时所有请求继续打 DB，形成二次雪崩。
- **代价**：业务要能处理旧值/默认值；需要开关和演练。
- **适用边界**：所有缓存架构。没有降级策略的缓存层，在故障时等于没有。

---

## 5. 反例与边界

| 看起来对的用法 | 实际问题 | 正确做法 |
|---|---|---|
| 所有 key TTL 都设 1 小时 | 同一时刻全部过期，DB 雪崩 | TTL jitter + 分批预热 |
| 缓存 miss 就直接查 DB | 穿透/击穿/雪崩都放大 | 负缓存/Bloom/singleflight/限流 |
| 更新 DB 后更新缓存 | 并发写顺序可能反，缓存被旧值覆盖 | 更新 DB 后删除缓存 |
| 删除缓存失败只打日志 | 旧值一直存在 | 重试/消息队列/延迟双删/CDC |
| 用 Bloom 但从不预热 | 存在的 key 被误判不存在 | 启动时从 DB 快照/CDC 预热 |
| 热 key 只靠加 Redis 节点 | key 还是落一个槽/节点 | 本地缓存/拆 key/读副本 |
| 缓存故障时继续全量回源 | DB 被打挂，二次雪崩 | 限流/熔断/降级/本地缓存 |
| 认为缓存命中就一定是新值 | 可能命中旧值 | 版本/TTL/写后删/强一致读 |
| 负缓存 TTL 很长 | 新数据长时间不可见 | 短 TTL + 主动失效 |
| 只监控命中率 | 命中率 99% 也可能被 1% 的回源打挂 | 同时看回源 QPS/p99/DB 连接池 |

### 压力下会发生什么

- **批量过期**：回源 QPS 瞬间上升；singleflight 只能合并同 key，不能合并不同 key；需要 jitter/分批。
- **热 key 过期**：同 key 并发被 singleflight 合并，但第一个回源慢会拖慢所有等待者；本地缓存/逻辑过期更稳。
- **缓存集群故障**：所有请求同时 miss；如果 DB 没有限流/降级，会被打挂。需要 L1/熔断/降级。
- **DB 慢**：回源变慢，singleflight 等待队列变长；需要超时/降级，不能让等待者无限堆积。
- **写多读少**：缓存频繁失效，命中率低；可能不适合缓存，或需要写穿透/写回策略。
- **Cluster 热 key**：单槽单节点打满；加节点不会拆热 key；需要拆 key/本地缓存。
- **一致性要求高**：缓存 TTL 内可能读到旧值；强一致读走 DB/主库，或版本校验。

---

## 6. 最小实现（C++20）

> 目标：把「cache-aside + 负缓存 + Bloom + singleflight + 逻辑过期 + TTL jitter + 降级」做成能跑、能测、能破坏的小系统。不是生产级缓存，但五个坑都有对应测试。

### 6.1 文件与结构

```text
day-021-cache-pitfalls/
├── README.md
└── code/
    ├── CMakeLists.txt
    ├── main.cpp                  # 命令行入口
    ├── demo.cpp                  # 五个坑的现场演示
    ├── bench.cpp                 # 命中/回源/穿透护栏
    ├── src/
    │   ├── common.hpp            # i64/u64
    │   ├── bloom.hpp/.cpp        # Bloom filter
    │   ├── lru_cache.hpp/.cpp    # 有界 LRU + TTL/逻辑过期
    │   ├── database.hpp/.cpp     # 慢 DB + 故障注入
    │   ├── singleflight.hpp/.cpp # 同 key 回源合并
    │   └── cache_aside.hpp/.cpp  # 读/写编排 + 负缓存 + 降级
    └── tests/
        ├── test_support.hpp/.cpp
        ├── test_registry.cpp     # 14 个用例
        └── tests_cache.cpp       # 五个坑 + LRU/Bloom/统计
```

职责边界：`LruCache` 不知道 DB；`SingleFlight` 不知道缓存；`CacheAside` 只做编排。所有文件低于 600 行（最大 `cache_aside.cpp` 约 145 行）。

### 6.2 读路径

```cpp
LookupResult CacheAside::get(const std::string& key, i64 now_ms) {
    std::optional<CacheEntry> cached = cache_.get(key, now_ms, true);
    if (cached) {
        if (cached->negative) return miss;
        if (now_ms < cached->stale_at_ms) return hit(cached->value);
        if (now_ms < cached->expire_at_ms) return stale(cached->value);
        cache_.erase(key);
    }

    if (use_bloom && !bloom_.might_contain(key)) {
        cache_.set(key, negative_entry(now_ms));
        return miss;
    }

    try {
        auto value = flight_.do_call(key, [&] { return db_.get(key); });
        if (value) {
            cache_.set(key, make_positive(*value, now_ms));
            bloom_.add(key);
            return hit(*value);
        }
        cache_.set(key, negative_entry(now_ms));
        return miss;
    } catch (...) {
        if (cached && now_ms - cached->expire_at_ms <= stale_window) {
            return degraded(cached->value);  // DB 挂了，返回旧值
        }
        throw;
    }
}
```

### 6.3 singleflight

```cpp
std::optional<std::string> SingleFlight::do_call(const std::string& key, Loader loader) {
    std::unique_lock lock(mu_);
    auto it = calls_.find(key);
    if (it != calls_.end()) {
        auto call = it->second;
        cv_.wait(lock, [&] { return call->done; });
        if (call->error) std::rethrow_exception(call->error);
        return call->result;
    }

    auto call = std::make_shared<Call>();
    calls_[key] = call;
    lock.unlock();

    try { call->result = loader(); }
    catch (...) { call->error = std::current_exception(); }

    lock.lock();
    call->done = true;
    calls_.erase(key);
    lock.unlock();
    cv_.notify_all();

    if (call->error) std::rethrow_exception(call->error);
    return call->result;
}
```

### 6.4 逻辑过期与降级

```cpp
CacheEntry CacheAside::make_positive(std::string value, i64 now_ms) {
    const i64 ttl = config_.ttl_ms + jitter(rng_);
    const i64 stale_at = now_ms + ttl;
    return CacheEntry{std::move(value),
                      stale_at + config_.stale_window_ms,
                      stale_at, false};
}
```

- `stale_at`：逻辑过期，之后返回旧值并等待刷新；
- `expire_at`：硬过期，之后连旧值都不返回（除非 DB 故障降级）。

### 6.5 运行

```bash
cd step1/week-03-redis/day-021-cache-pitfalls/code
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

其他入口：

```bash
./build/cache_demo --demo
./build/cache_demo --bench
./build/cache_demo --list
./build/cache_demo --case singleflight
```

### 6.6 预期输出（节选）

```text
== 1. 穿透：Bloom + 负缓存 ==
  100 次不存在的 key 查询，DB gets=0，penetration_prevented=100

== 2. 击穿：singleflight ==
  8 个并发 miss，DB gets=1（没有单飞会是 8）

== 3. 雪崩：TTL jitter ==
  20 个 key 的逻辑过期时间有 18 种（jitter 0 时会同时过期）

== 4. 降级：DB 挂了返回 stale ==
  found=1 degraded=1 value=v1

== 5. 一致性：写后删缓存 ==
  before=old after=new（cache-aside：先更新 DB，再删 cache）
```

### 6.7 14 个用例

| 组 | 用例 | 验证的不变量 |
|---|---|---|
| 基础 | `lru_eviction` | 有界 LRU，真正的冷 key 被淘汰 |
| 基础 | `lru_ttl` | 硬过期删除，逻辑过期可读 |
| 基础 | `bloom` | 无假阴性；只回答“可能/一定不” |
| 基础 | `cache_hit_miss` | 一次回源，第二次命中 |
| 穿透 | `negative_cache` | 不存在也缓存；TTL 后重新回源 |
| 穿透 | `penetration_bloom` | Bloom 挡住不存在 key，不查 DB |
| 击穿 | `singleflight` | 8 并发 miss 只回源 1 次 |
| 击穿 | `stale_serve` | 逻辑过期返回旧值，不查 DB |
| 雪崩 | `avalanche_jitter` | 20 个 key 的过期时间被摊开 |
| 一致性 | `write_invalidate` | 写后删缓存，下一次读新值 |
| 降级 | `db_failure_stale` | DB 挂了返回 stale |
| 刷新 | `refresh_updates` | 强制刷新替换旧值 |
| 观测 | `stats` | hit/miss/db_loads 计数 |
| 容量 | `capacity` | 缓存容量上限 + LRU 淘汰 |

### 6.8 基准（本机实测）

环境：Windows 11 + MinGW-w64 g++ 15.2，Release（`-O2`），单线程。

| 实验 | 结果 |
|---|---|
| 100 万次缓存命中 | 约 18ms；DB gets=1 |
| 1 万个 cold key 回源 | 约 4ms；db_loads=10001 |
| 10 万个不存在 key | 约 15ms；DB gets=0；Bloom 拦截 100000 |

数字只说明量级；真实系统还要加上网络、序列化、连接池和 DB 延迟。

### 6.9 三个实现坑

1. **Bloom 没预热。** 第一版 `CacheAside` 构造时 Bloom 为空，DB 里已有的 key 被误判为「一定不存在」，直接返回 miss。修复：构造时从 DB keys 预热；生产里要从快照/CDC 同步。
2. **把 `stale_at` 和 `expire_at` 混成一个 TTL。** 只有硬 TTL 时，逻辑过期后直接 miss，仍然会击穿；拆成 `stale_at`（可返回旧值）和 `expire_at`（硬删）后，才能做 stale-while-revalidate 和降级。
3. **singleflight 的等待者被第一个请求的异常吞掉。** 第一版只保存结果、不保存异常，等待者拿到空值；改成保存 `exception_ptr` 并 `rethrow`，保证失败语义一致。

### 6.10 生产化缺口

这个实现刻意省略了：

1. **多级缓存一致性**：没有 L1 失效广播；
2. **热 key 探测/拆分**：没有自动热点识别、key 副本；
3. **真实 Bloom 同步**：只从 DB 快照预热，没有 CDC/删除重建；
4. **延迟双删/版本号/CDC**：写路径只有「写 DB + 删 cache」；
5. **分布式限流/熔断**：没有 DB 连接池保护；
6. **缓存集群**：单机 LRU，没有 Redis Cluster/主从；
7. **序列化/压缩**：value 直接是 string；
8. **多 key/批量**：没有 MGET/pipeline；
9. **观测**：没有直方图/热 key 分布/TTL 分布；
10. **故障演练**：没有网络分区、缓存节点故障、DB 慢查询的注入。

这些缺口不影响本课的核心不变量，但在生产环境里，每一个都可能变成事故。

---

## 7. 如何借鉴到自己的项目

### 7.1 可以复用的模式

- **Cache-Aside**：读 miss 回填、写后删缓存。
- **负缓存 + Bloom**：挡住确定不存在的查询。
- **singleflight**：同 key 并发回源合并。
- **逻辑过期 + stale-while-revalidate**：热 key/读多写少。
- **TTL jitter**：批量写入/预热。
- **降级返回 stale**：DB/缓存故障时保命。
- **版本/CDC**：对一致性要求高的写路径。

### 7.2 接口清单

```text
[ ] 缓存 key 的 TTL 是否有 jitter？批量写入是否分批？
[ ] 不存在的 key 是否会被负缓存/Bloom 挡住？
[ ] 同 key 并发 miss 是否合并？等待超时是多少？
[ ] 热 key 是否有本地缓存/拆 key/读副本？
[ ] 写路径是否先更新 DB 再删缓存？删除失败如何补偿？
[ ] 是否接受 TTL 内的旧值？强一致读走哪里？
[ ] DB/缓存故障时的降级返回值是什么？
[ ] 命中率、回源 QPS、回源 p99、最老 TTL、热 key 是否有监控？
[ ] 缓存容量/淘汰策略是否显式？是否会被大 key 打爆？
[ ] 是否做过缓存集群故障/DB 慢查询演练？
```

### 7.3 迁移步骤

1. **先加观测**：命中率、回源 QPS、p99、DB 连接池、TTL 分布。
2. **加负缓存/Bloom**：先解决穿透。
3. **加 singleflight**：解决同 key 击穿。
4. **加 TTL jitter/逻辑过期**：解决批量过期/热 key 尖刺。
5. **加降级**：DB/缓存故障时返回 stale/默认值/错误。
6. **改写入路径**：写后删 + 重试/延迟双删/CDC。
7. **做故障注入**：批量过期、热 key、缓存集群挂、DB 慢。

### 7.4 决策表

| 场景 | 建议 | 理由 |
|---|---|---|
| 读多写少、能接受短暂旧值 | cache-aside + TTL | 简单、收益高 |
| 有大量不存在 ID 查询 | 负缓存 + Bloom | 挡住穿透 |
| 热 key 秒杀 | 本地缓存 + singleflight + 逻辑过期 | 抗尖刺 |
| 强一致读 | 直读 DB/主库，或版本校验 | 缓存 TTL 内可能旧 |
| 写多读少 | 评估是否值得缓存 | 命中率低、失效频繁 |
| 缓存集群故障要求可用 | L1 + 降级 + 限流 | 防止二次雪崩 |

---

## 8. 练习

**基础**

1. 把 `negative_ttl_ms` 改成 10ms，观察新数据出现后的可见性。
2. 把 `jitter_ms` 改成 0，跑 `avalanche_jitter`，观察过期时间分布。
3. 给 `CacheStats` 加一个 `db_load_failures` 计数。

**进阶**

1. 实现「延迟双删」：写后删一次，延迟 500ms 再删一次，模拟并发回填。
2. 实现版本号缓存：value 带版本，回填时旧版本不覆盖新版本。
3. 实现本地缓存 L1 + Redis L2 的两级读路径，并处理 L1 失效。
4. 实现热 key 探测：采样 key 的 QPS，超过阈值自动写本地缓存。

**挑战**

1. 设计一个「商品详情缓存」方案：QPS 50 万、热点 100 个商品、DB 只能承受 2 万 QPS、允许 1 秒旧值。给出 TTL/jitter、本地缓存、singleflight、降级、监控。
2. 比较 cache-aside、write-through、write-behind：三者的写路径、丢数据风险、一致性边界分别是什么？
3. 写一页设计说明：如果缓存集群整体故障 5 分钟，你的系统如何保命？返回 stale、默认值还是错误？如何避免 DB 被打挂？

---

## 9. 自测题

<details>
<summary>点击展开答案</summary>

1. **问题**：缓存穿透和缓存击穿的区别是什么？
   **答案**：穿透是「key 根本不存在」，每次查都 miss；击穿是「key 存在但是热 key，过期瞬间大量并发同时 miss」。前者用负缓存/Bloom/参数校验，后者用 singleflight/逻辑过期/本地缓存。

2. **问题**：为什么更新 DB 后是删除缓存，而不是更新缓存？
   **答案**：更新缓存需要覆盖所有写路径，容易漏；并发写到达缓存的顺序可能与 DB 相反，旧值可能覆盖新值；删除是幂等的，下一次读自然回填。删除仍有一致性竞态，需要重试/延迟双删/版本/CDC。

3. **问题**：singleflight 能解决雪崩吗？
   **答案**：只能解决「同一个 key」的并发回源；雪崩是大量不同 key 同时过期/缓存故障，singleflight 合并不了不同 key。雪崩需要 TTL jitter、分批预热、高可用和降级。

4. **问题**：逻辑过期和硬 TTL 有什么区别？
   **答案**：硬 TTL 到点后缓存项不可用，读会 miss 回源；逻辑过期到点后仍返回旧值，同时后台刷新。前者简单但会击穿，后者用「短暂旧值」换「无尖刺」，适合能接受 stale 的读。

5. **问题**：为什么 Bloom filter 不能删除 key？
   **答案**：Bloom 用多个 bit 表示「可能存在」，一个 key 对应多个 bit，其他 key 也共享这些 bit；清除一个 key 的 bit 可能把其他 key 误判为不存在（假阴性）。需要计数 Bloom/定期重建，或接受删除后假阳性。

6. **问题**：热 key 为什么加 Redis 节点不一定有用？
   **答案**：Cluster 按 key 的槽分片，同一个 key 永远落同一个槽/节点；加节点不会拆分这个 key 的流量。需要本地缓存、key 拆分/副本、读副本或限流。

7. **问题**：缓存故障时，为什么不能直接让所有请求回源 DB？
   **答案**：回源 QPS 可能远超 DB 容量，导致 DB 被打挂，形成二次雪崩；需要限流、熔断、stale/默认值降级、本地缓存。

8. **问题**：写出 cache-aside 的一个并发不一致场景及至少两种缓解。
   **答案**：读线程 miss 后读到 old，写线程更新 DB 为 new 并删缓存，读线程随后回填 old，缓存变旧。缓解：延迟双删、版本号比较、CDC/binlog 失效、短 TTL、强一致读走 DB。

</details>

---

## 10. 模式卡片

```text
模式名称：Cache-Aside + 五道护栏
解决什么问题：用缓存降低延迟，同时避免穿透/击穿/雪崩/热 key/一致性问题。
核心机制：读 miss 回填；写后删缓存；负缓存/Bloom 挡穿透；singleflight 挡击穿；
          TTL jitter 挡雪崩；本地缓存/拆 key 挡热 key；版本/CDC 兜一致性。
代价/限制：副本会旧；护栏增加复杂度；降级返回旧值/默认值；热 key 仍需业务改造。
不适用场景：强一致读；写多读少；无法接受任何旧值的场景。
一个最小例子：GET -> L1 miss -> L2 miss -> Bloom 说不存在 -> 负缓存返回；
          热 key 过期 -> singleflight 只回源一次；DB 挂了 -> 返回 stale。
```

```text
模式名称：逻辑过期 + stale-while-revalidate
解决什么问题：热 key 硬过期瞬间的并发回源尖刺。
核心机制：value 带 stale_at；到点后先返回旧值，后台 singleflight 刷新；
          硬 expire_at 只用于最终清理/降级边界。
代价/限制：返回旧值；刷新失败要告警/继续服务；需要业务接受短暂不一致。
不适用场景：强一致读；旧值会造成资损/安全问题的场景。
一个最小例子：TTL=1s，stale_window=5s；1s 后读返回旧值，后台刷新；
          6s 后仍未刷新成功则按降级策略处理。
```

---

## 11. 下次预习

- **Day 22 · Kafka 日志：分段、索引与零拷贝**，这是 W4 的第一课。
- 下一课进入新的 week，按规则必须先有 `step1/week-04-messaging/00-primer.md`；如果还没有，下一次会先写 primer，再进入 Kafka。
- 带着三个问题读：
  1. Kafka 的 partition 日志为什么是「分段 + 索引」而不是一个大文件？
  2. `sendfile`/zero-copy 省掉了哪几次拷贝？
  3. leader epoch / HW / LEO 如何决定一条消息对消费者是否可见？
- 回看本文的 2.1 和 3.5：多级缓存、CDC 失效和 Kafka 日志其实是同一类「副本 + 进度 + 失效」问题。

---

## 参考资料

- Redis 官方文档：[Client-side caching](https://redis.io/docs/latest/develop/clients/client-side-caching/)、[EXPIRE](https://redis.io/commands/expire/)、[Key eviction](https://redis.io/docs/latest/develop/reference/eviction/)（访问日期 2026-11-30）。
- Caffeine 文档：[LoadingCache](https://github.com/ben-manes/caffeine/wiki/Population)、[RefreshAfterWrite](https://github.com/ben-manes/caffeine/wiki/Refresh)（访问日期 2026-11-30）。
- Go `golang.org/x/sync/singleflight` 文档（同 key 回源合并）。
- Martin Kleppmann, *Designing Data-Intensive Applications*，第 1、5 章（缓存与复制的一致性边界）。
- 本仓库：[Day 16 过期删除与淘汰](../day-016-expire-evict/README.md)、[Day 19 Redis Cluster](../day-019-cluster/README.md)、[Day 20 Streams](../day-020-streams/README.md)。
- 本课代码：[src/](code/src/)、[tests/](code/tests/)、[main.cpp](code/main.cpp)、[CMakeLists.txt](code/CMakeLists.txt)。
