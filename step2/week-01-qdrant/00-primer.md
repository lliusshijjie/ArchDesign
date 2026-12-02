---
week: 1
theme: "Qdrant 向量检索"
days: "01–07"
status: ready
---

# Week 01 入门 · Qdrant 向量检索

假设客服系统要找十条与你的新问题相似的历史工单。工单已被表示成向量。查询时还要限定租户和时间范围，再按相似程度取前十条。

## 0. 先画出一次查询

简单做法是逐条计算距离并挑出最近的十条。数据多时，这条路径的成本会随着参与比较的向量增加。图索引让查询只访问部分候选，代价是可能错过某些真正的近邻。要衡量这个代价，先用精确路径算出同一查询的参考答案。

```mermaid
flowchart LR
    Q[查询向量与过滤条件] --> B[精确路径]
    Q --> A[索引路径]
    B --> E[精确 Top K]
    A --> H[索引返回的 Top K]
    E --> R[比较结果并计算 Recall@K]
    H --> R
```

同一次查询的两条路径要共用数据快照、距离度量、过滤条件和 K。改变图搜索预算时，只改这一项。否则无法解释召回率或距离计算次数为什么变化。

## 1. 先掌握的术语

| 术语 | 在例子里的含义 | 哪天读 |
|---|---|---|
| 精确 Top-K | 在所有满足条件的工单中逐条比较，拿到最近的 K 条 | Day 01 |
| HNSW | 一个把向量连成多层近邻图的索引，搜索可以逐层缩小范围 | Day 02 |
| `hnsw_ef` | 查询时允许跟踪的候选规模，会影响遍历成本和召回率 | Day 03 |
| Payload | 工单所属租户、时间或标签等可供过滤的元数据 | Day 04 |
| 量化与重排 | 先用较紧凑的表示筛选候选，再用更高精度重新排序 | Day 05 |
| Segment | 承载部分向量、索引和元数据的存储单位 | Day 06 |

## 2. 本周要验证什么

- 给定相同查询，限制候选预算会漏掉哪些 ID？用精确 Top-K 算出 Recall@K，并记录搜索做了多少次距离计算。
- 加入租户过滤后，查询仍须只返回允许的工单。实验要同时报告合规结果的召回率和候选范围。
- 并排比较预算不足与过滤过窄。前者可通过探索更多候选缓解，后者需要理解过滤后实际剩下的数据量和图的可达性。

## 3. 从请求入口找到本周在读的代码

用 Qdrant v1.15.0 的一条普通稠密向量查询定位仓库。先看每层交给下一层的对象，再回到当天讨论的分支。

| 查到哪里 | 这一层负责什么 | 接下来读哪节 |
|---|---|---|
| `src/actix/api/query_api.rs` 的 `query_points` | 接收 `/collections/{name}/points/query`，转换请求，带上 shard 选择和读取参数交给 `TableOfContent`。 [REST 入口](https://github.com/qdrant/qdrant/blob/v1.15.0/src/actix/api/query_api.rs#L26) | 周复盘从这里追请求 |
| `lib/storage/.../toc/point_ops.rs` 到 `Collection::query_batch` | 按 collection 名称找到服务对象。Collection 将查询分发到所选 shard 并合并 shard 的结果。 [TableOfContent](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/storage/src/content_manager/toc/point_ops.rs#L349) · [Collection 查询](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection/query.rs#L147) | 区分 shard 级和段级的合并 |
| `LocalShard::do_search` 与 `SegmentsSearcher` | 把查询送到 shard 内的段集合，执行局部搜索，并处理来自各段的候选。 [本地搜索](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/shards/local_shard/search.rs#L126) · [候选合并](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/segments_searcher.rs#L87) | Day 06 的代理、版本和发布 |
| `lib/segment` 与 `lib/quantization` | 在一个段内管理向量、payload、ID 和索引，决定扫描或图搜索，按配置做压缩评分和重排。 [HNSW 路由](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/hnsw.rs#L1241) · [量化编码](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/quantization/src/encoded_vectors_u8.rs) | Day 01–05 的局部搜索机制 |

读库练习。看到加入过滤后少返回几条结果，先确定过滤条件在哪一层形成，再找哪个 segment 选择了哪条路径，最后检查合并前后缺的是哪些 ID。能说清这三处的职责，就能用前五课的实验逐项缩小范围。

第一遍先看图、术语和实验输出。第二遍拿着一次具体查询追到源码中的分支。开始读 [Day 01 · 精确 Top-K 与 Recall@K](day-001-exact-top-k/README.md)。

[Qdrant 索引文档](https://qdrant.tech/documentation/manage-data/indexing/) · [Qdrant 召回率指南](https://qdrant.tech/documentation/tutorials-search-engineering/ann-recall/)
