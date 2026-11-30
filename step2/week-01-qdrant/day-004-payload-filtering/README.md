---
day: "04"
title: "Payload 过滤与搜索策略"
tool: "Qdrant v1.15.0"
source:
  - "lib/segment/src/index/hnsw_index/hnsw.rs: HNSWIndex::search, search_vectors_plain, search_with_graph"
  - "lib/segment/src/index/query_estimator.rs: combine_must_estimations, adjust_to_available_vectors"
  - "lib/segment/src/index/sample_estimation.rs: sample_check_cardinality"
  - "lib/segment/src/index/struct_payload_index.rs: query_points, iter_filtered_points"
  - "lib/segment/src/index/hnsw_index/point_scorer.rs: FilteredScorer::check_vector, score_points"
patterns:
  - "用基数区间选择执行路径"
  - "候选生成和向量评分分开"
  - "在搜索路径上检查候选资格"
  - "按查询分组评估召回与代价"
prerequisites:
  - "Day 01 精确 Top-K 与 Recall@K"
  - "Day 02 图入口与邻接遍历"
  - "Day 03 HNSW 查询预算"
estimated_minutes: 110
primary_language: "C++20"
secondary_language: "Rust"
---

# Day 04 · Payload 过滤与搜索策略

> 同一个向量查询加上不同的租户与时间条件，候选量和图的可达范围都会变。Qdrant 先估计剩多少，再决定枚举候选或沿图搜索。

## 0. 本次问题

一位客服查找租户 A 最近几天的相似工单。租户 A 的历史库可能很大，最近一天却只有两条记录。另一位客服查整个月，可能有数万条。在查询向量和 `K` 相同的情况下，第一位客服适合先找出两个候选逐一打分，另一位则需要权衡完整打分的代价。

沿用前三课的精确参考和图遍历，今天回答四件事。

1. 为什么先取全局 Top-K 再过滤，可能少返回本来符合条件的记录？
2. 只知道两个条件各命中多少，怎样为二者交集划定可能范围？
3. Qdrant 什么时候仅靠区间就能选路，什么时候要补做抽样？
4. 过滤会删掉图上的哪些通路，额外的 payload 边能修复哪一部分？

## 0.5 手算一个漏失

从近到远，全库前三条依次是 `A2、B3、A7`。查询租户 A 且 `K=2`。取全库前二再过滤，只剩 `A2`。正确的参考答案是先限定租户 A，再按距离取 `[A2, A7]`。区别来自 Top-K 的截断时机。候选不合格时，它仍能提前占用全局结果的一个名额。

实践中要按**同一个过滤条件**计算参考结果与 Recall@K。若只有一条符合条件，返回那一条即可，分母为 1。没有符合条件的记录时，本课把它记为空查询。

## 1. 设计背景与约束

### 1.1 Payload 索引同时服务选路与执行

把租户、时间等向量之外的字段称为 payload。字段索引可以给出两类信息。第一类是预计有多少匹配，用于决定先扫还是走图。第二类是哪些候选 ID 值得逐项验证，用于减少元数据扫描范围。小候选路径开销低，需要候选能被高效定位。条件没建索引时，即使只有少数向量参与打分，仍可能先检查很多条 payload。[Qdrant 索引文档](https://qdrant.tech/documentation/manage-data/indexing/)

### 1.2 交集的数量可以先划区间

假设 segment 有 `N` 条有效记录，租户条件命中 `a` 条，时间条件命中 `b` 条。两者交集最少为 `max(0, a+b−N)`，最多为 `min(a,b)`。上界来自较小集合的大小，下界来自集合尽量不重叠时能占用的总空间。真实交集取决于租户与日期的关联。

在 8 条记录里，租户 A 有 4 条，前三天共有 6 条。A 的 4 条中，最多 2 条可落在前三天之外，所以下界是 2。前三天完全可以覆盖租户 A 的所有记录，所以上界是 4。区间为 `[2,4]`。如果执行阈值是 3，该区间仅凭边际计数无法决定选哪条路。

Qdrant 的 `combine_must_estimations` 也用保守上下界合并 `must` 条件。它另有 `exp` 方便估算和选取主要索引入口。字段之间相互关联时，单个期望值的误差可能很大，路由因此先看 `min` 和 `max`。[过滤估算源码](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/query_estimator.rs#L116)

## 2. 数据流与状态

```mermaid
flowchart TD
    Q[查询向量与租户日期条件] --> E[Payload 索引估计基数]
    E --> A[换算为可用向量的区间]
    A --> D{区间与扫描阈值}
    D -->|最大值低于阈值| S[枚举匹配 ID 并逐个评分]
    D -->|最小值高于阈值| G[带条件遍历 HNSW]
    D -->|区间碰到或跨过阈值| M[抽样检查匹配率]
    M --> S
    M --> G
    S --> R[按候选分数输出 Top K]
    G --> R
```

这里的阈值比较跟源码一致，两边都是严格不等号。`max == threshold` 或 `min == threshold` 时走抽样判定。`exact` 和 HNSW 关闭时还有一个更早的直接扫描分支，详见下一节。

以下是实验中 `T=3` 时能在纸上预先验证的一组中间状态。日期范围采用左闭右开。

| 过滤条件 | 单条件计数 `a, b` | 估计区间 | 路由阶段的决定 | 实际命中 |
|---|---|---|---|---|
| A 且第 2 天 | `4, 2` | `[0,2]` | 上界低于 3，扫候选 | `{2}` |
| A 且前 3 天 | `4, 6` | `[2,4]` | 跨过 3，交给抽样 | `{0,2,5}` |
| A 且全日期 | `4, 8` | `[4,4]` | 下界高于 3，走图 | `{0,2,5,7}` |

计划选择只使用区间，结果仍须根据完整过滤条件计算。估计出 4 个并不等于图能访问其中 4 个，入口和连边仍决定搜索覆盖。

## 3. Qdrant v1.15.0 源码关键路径

沿着单个 segment 的带过滤近邻查询读到局部 Top-K。示例使用一个稠密向量和两个 `must` 条件，先用普通近邻参数观察选路，再用 `exact` 得到对照答案。

### 3.1 `HNSWIndex::search` 处理显式扫描与常规选路

`Some(query_filter)` 分支先检查 `exact` 与 `is_hnsw_disabled`。满足任一条件就进入 `search_vectors_plain`。常规路径调用 `payload_index.estimate_cardinality`，拿到以点为基准的 `[min, exp, max]`，然后调用 `adjust_to_available_vectors`。后者降低下界以容纳“所有失效向量都在命中集合里”的情形，同时令上界不超过可用向量数。公开的 `full_scan_threshold` 以向量数据大小配置，HNSW 初始化时按平均向量大小换算为可比较的条数。[过滤入口与分支](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/hnsw.rs#L1303) · [可用向量修正](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/query_estimator.rs#L25) · [阈值换算](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/hnsw.rs#L143)

### 3.2 `min`、`max` 与抽样如何选路

当 `query_cardinality.max < full_scan_threshold`，调用 `search_vectors_plain`。当 `query_cardinality.min > full_scan_threshold`，调用 `search_vectors_with_graph`。中间地带用过滤上下文在可用向量上抽样。`sample_check_cardinality` 最多检查 1000 个采样点，按已采样数和命中数估计总体基数及其置信区间。整个置信区间移到阈值一侧时可提前停止，到上限后比较最后的点估计与阈值。这一步的 sampling 决定成本路径，真正的查询仍要执行完整谓词。[三路分支](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/hnsw.rs#L1334) · [抽样判定](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/sample_estimation.rs#L34)

### 3.3 扫描分支先枚举完整匹配的 ID

`search_vectors_plain` 调用 `StructPayloadIndex::query_points`，再把匹配 ID 传给 `search_plain` 逐向量打分。`iter_filtered_points` 可以使用基数估计选出的 `primary_clauses` 找 ID，去重后再检查未被索引入口保证的条件。没有可用入口时，迭代当前 ID 并检查完整过滤。多个查询向量共享同一个条件时，这批过滤结果也可以复用。候选 ID 与可用向量相交后，scorer 才计算向量距离并保留分数最佳的 K 个结果。[候选枚举](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/struct_payload_index.rs#L618) · [过滤候选评分](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/hnsw.rs#L1074)

### 3.4 图分支在每轮扩展时检查条件

`search_with_graph` 给 `FilteredScorer` 注入过滤上下文。`GraphLayers::get_entry_point` 会检查入口是否适用。展开当前点时，`score_points` 先保留通过 `check_vector` 的邻居，再对保留的 ID 打分。该函数同时检查删除标记和 payload 条件。不合格邻居在这条基础遍历路径里少了一次打分机会，也不再作为拓展下一跳的节点。图最后从已发现的合格候选中截取 Top-K。[图搜索入口](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/hnsw.rs#L923) · [入口检查](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/graph_layers.rs#L223) · [邻居过滤](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/point_scorer.rs#L151)

### 3.5 Payload 边在建图时提供可走路线

如果原图的连接线常穿过其他租户，过滤后同租户节点可能落在不同连通分量。构建阶段可以按已索引字段的 payload block 形成符合条件的局部连接，再合并到主图。这样一次过滤能保住更多通向合格节点的路线。额外边同时增加建图时间和图存储，一个字段的连接也无法保证任意多条件交集仍连通。本课用手工补边展示这个原理。[Payload block 建图](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/hnsw.rs#L525) · [Filterable HNSW](https://qdrant.tech/documentation/manage-data/indexing/#filterable-hnsw)

这条路径要守住两个不变量。每条返回记录满足完整过滤条件，结果按同一种度量排名。前者在两条分支都必须保证，后者的覆盖范围在图分支受可达性和搜索宽度影响。

## 4. 可迁移的设计技巧

| 技巧 | 收益 | 成本与边界 |
|---|---|---|
| 用 `min` 和 `max` 选路 | 区间明确在一侧时，无需再付抽样成本 | 条件高度相关时区间可能很宽，抽样本身也有成本 |
| 先完成候选资格判断，再分配 Top-K 名额 | 合格候选能得到它本来应有的位置 | 需要访问 payload 索引或在遍历时检查条件 |
| 在候选少时做完整评分 | 容易给出精确参考结果，也能查询断连的点 | 候选多时会消耗大量评分与数据读取 |
| 把资格过滤纳入图拓扑设计 | 可以减少过滤后隔着无效节点的断连 | 附加边消耗空间与构建时间，组合条件仍可能断连 |
| 分开记录元数据检查量和向量评分量 | 可以解释候选很少却仍然慢的查询 | 需要在两个阶段增加计数，线上还要结合缓存和延迟观察 |

## 5. 反例与边界

**全局 Top-K 截断后再筛。** 固定的全局超采样只能提高遇到合格点的机会。当最接近的合格点都排在截断位置之后时，会少返回记录。用相同条件的精确结果检验时，漏失会马上暴露。

**放宽 `ef` 想跨过一条不存在的边。** 提高宽度可保留更多已发现的候选方向。若通过过滤后的入口只能到一个孤点，宽度再大仍然只有那个点。应检查匹配子图的连通性与入口，必要时按候选规模比较图搜索和完整扫描。

**把命中少等同于 payload 处理少。** 忽略元数据索引是否可用时，容易只测到向量评分为数很小，漏掉先前的大量 payload 检查。把索引查找、完整条件检查与评分分别计数。

## 6. C++20 实验

### 6.1 固定数据与对照组

查询坐标固定为 `0`，`K=2`，距离使用平方 L2。ID 依次连接成原始双向链。日期与租户索引按同一份数据建立，供候选枚举和路由估算使用。

| ID | 租户 | 日期 | 向量坐标 |
|---:|---|---:|---:|
| 0 | A | 1 | 8 |
| 1 | B | 1 | 7 |
| 2 | A | 2 | 0 |
| 3 | B | 2 | 1 |
| 4 | B | 3 | 2 |
| 5 | A | 3 | 10 |
| 6 | B | 4 | 3 |
| 7 | A | 4 | 4 |

预先写下三个预测。只看租户 A 第 2 天时，扫描要几次打分？取全局前二再过滤时，会漏掉 A 的哪个 ID？只让符合 A 的点参与图遍历，从 ID 0 能到哪几个节点？

| 文件 | 职责 |
|---|---|
| `code/payload_index.hpp` 与 `code/payload_index.cpp` | 按租户组织日期有序的 ID 列表，用二分定位窗口，估计区间并选路 |
| `code/filter_lab.cpp` | 比较扫描、截断后过滤和两张图，验证路由与结果 |
| `code/main.cpp` | 分发三个 CTest 场景 |
| Day 02 `graph_search.cpp` | 实现有界队列的图遍历，直接复用并统计评分 |

路由实验验证直接扫描、直接走图与进入抽样的条件。抽样在真实 Qdrant 的源码环节讲解。图实验先在固定底层图上构造合格点的诱导子图，然后交给复用的 [Day 02 图搜索](../day-002-hnsw-graph-search/code/graph_search.cpp)，而 Qdrant 在遍历中检查条件。`vector_scores` 只计向量距离调用，索引查找和实验的子图构造应单独估算。

### 6.2 运行

从仓库根目录运行。Windows 用 Python 3 和 Ninja 将构建放进系统临时目录。

```powershell
@'
from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess

source = Path('step2/week-01-qdrant/day-004-payload-filtering/code').resolve(strict=True)
with TemporaryDirectory(prefix='archdesign-day004-') as build:
    subprocess.run(['cmake', '-S', str(source), '-B', build, '-G', 'Ninja'], check=True)
    subprocess.run(['cmake', '--build', build, '--parallel', '2'], check=True)
    subprocess.run(['ctest', '--test-dir', build, '--output-on-failure', '-V'], check=True)
'@ | python -
```

<details>
<summary>WSL 运行命令</summary>

```bash
(
    set -e
    build_dir=$(mktemp -d -t archdesign-day004.XXXXXX)
    trap 'cmake -E remove_directory "$build_dir"' EXIT
    cmake -S step2/week-01-qdrant/day-004-payload-filtering/code -B "$build_dir"
    cmake --build "$build_dir" --parallel 2
    ctest --test-dir "$build_dir" --output-on-failure -V
)
```

</details>

### 6.3 实测 A · 从区间选择路径

`cardinality_routing` 得到与第 2 节一致的三行。附加的空租户 Z 返回 `[0,0]` 与空候选，区间恰好碰到阈值的两个用例进入抽样判定。窄查询从索引得到唯一候选，实测输出为 `indexed narrow scan ids=[2] vector_scores=1`。`K=2` 时这个结果已经覆盖了所有合格记录。

### 6.4 实测 B · Top-K 截断把谁提前丢掉

宽查询限定 A 且包含全日期。全库前二是 `[2,3]`，其中 `3` 属于 B。

| 路径 | 向量评分次数 | 输出 ID | Recall@2 |
|---|---:|---|---:|
| 先筛再完整扫描 | 4 | `[2,7]` | 1.00 |
| 全量评分，取全局前二，再过滤 | 8 | `[2]` | 0.50 |

全局路径给 8 个点都打了分，仍然漏掉 `7`。`7` 位于全局第 5 名，截取前二时它已被丢弃，后续过滤只能从这两项中挑选。

### 6.5 实测 C · 同样的 `ef`，不同的连通性

原图是 `0 ↔ 1 ↔ 2 ↔ 3 ↔ 4 ↔ 5 ↔ 6 ↔ 7`。把租户 B 的节点去掉后，A 的 `0、2、5、7` 全部孤立。新增 `0 ↔ 2`、`2 ↔ 5`、`5 ↔ 7` 后，四个点从入口都可达。两个图场景固定入口 `0`，`ef=8`。

| 路径 | 向量评分次数 | 输出 ID | Recall@2 |
|---|---:|---|---:|
| 原图按 A 过滤 | 1 | `[0]` | 0.00 |
| 补边后按 A 过滤 | 4 | `[2,7]` | 1.00 |
| 先筛再完整扫描 | 4 | `[2,7]` | 1.00 |

补边让搜索能发现正确结果。这个小样本的补边图和候选扫描都给四个点打了分，实际服务再用更大的查询集测召回率、总读取量与延迟。

2026-11-30 在 Windows 的 GCC 15.2 / Ninja 和 WSL Ubuntu 的 GCC 13.3 上分别通过 **3/3**，结果一致。两套构建均使用系统临时目录，并在测试后清理。

## 7. 如何迁移到自己的检索链路

- **接口**。将必需的范围条件传到候选生成层，明确时间窗口的边界和 `K` 不足时的响应语义。精确与近似入口使用相同的条件。
- **测试**。覆盖命中 0 条、命中少于 `K`、基数恰好到扫描阈值、过滤使图断开这四类，用相同过滤下的全量结果对照。
- **观测**。按租户和过滤后命中比例统计候选数、元数据检查数、向量评分数以及延迟。源码里的 `filtered_small_cardinality` 与 `filtered_large_cardinality` 可以查路由所处的类别。[Qdrant 统计项](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/hnsw.rs#L1392)
- **变更**。在同一份数据和查询集上调整字段索引或扫描阈值，对照召回、p95 和构建成本，再决定是否推广。

## 8. 练习

1. **基础**。把日期改为第 2 到第 4 天，即 `[2,5)`，手算 `[min,max]` 与确切 ID，再把查询加到 `routing` 的用例中。
2. **进阶**。保持 `ef=8`，移除三条新增边中的一条，预测从 0 可达的节点与 Recall@2，改实验确认。
3. **挑战**。保持 A 的记录数和每一天的总数，重新分配记录所属租户，再比较区间与真实命中。找两组具有同样边际计数而交集不同的数据，说说抽样在这时为何有效。

## 9. 自测

<details>
<summary>查看答案</summary>

1. **为什么 `max < threshold` 可直接选择扫描？** 区间上界已经比阈值小，完整候选的基数只能更小或相等。
2. **为什么恰好 `max == threshold` 会进入抽样？** v1.15.0 的两条快路径用严格不等号，比较碰到阈值就进入剩余分支。
3. **添加 payload 边以后，为什么仍要检查每个邻居？** 连边只提供路径。某个请求可以再附加一次时间范围，不符合最终条件的点仍可能出现在邻接列表里。
4. **原图按 A 过滤为何 1 次评分却完全漏召回？** 起点是唯一可达节点，两个正确结果都在其它连通分量。扩大入围宽度也无法跨过被过滤的桥。

</details>

## 10. 模式卡片

| 模式 | 解决的问题 | 成本和边界 |
|---|---|---|
| 基数区间划分执行路径 | 确定性足够时快速选路 | 阈值附近要用额外信息缩小区间 |
| 合格集合内排序与截断 | 让有限的结果名额留给满足条件的点 | 索引枚举和过滤检查仍有执行成本 |
| 为常用过滤条件保留可达路径 | 减少合法近邻被过滤断桥隔离 | 需要额外构建与存储开销，组合条件可能继续断连 |

## 11. 下次预习

Day 05 学量化和重排。固定 Day 01 的精确参考，先思考把原始向量压缩后，为什么分数接近的两个候选可能交换顺序。再想一想重排只看到候选集合时，已经被量化排序淘汰的近邻会怎样。[Qdrant 量化文档](https://qdrant.tech/documentation/manage-data/quantization/)
