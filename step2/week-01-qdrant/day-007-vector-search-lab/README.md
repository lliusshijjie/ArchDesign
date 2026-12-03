---
day: "07"
week: 1
theme: "可测量的向量搜索"
days_covered: [1, 2, 3, 4, 5, 6]
delivered_on: "2026-12-03"
upstream: "Qdrant v1.15.0"
estimated_minutes: 110
primary_language: "C++20"
---

# Day 07 · 周复盘：可测量的向量搜索

工单检索出了一个回归。结果属于正确的租户，数量也符合 `limit`，但业务确认最相似的工单仍在时间范围内。你接手排查，需要回答三件事。查询落到了哪里？最近邻在哪一步消失？修复应写进哪一层的测试？

今天从 Qdrant 的 HTTP 入口走到段内搜索，再顺着候选走回响应。前 35 分钟追源码，接下来 45 分钟先预测再运行实验，最后 30 分钟用上游测试做一次变更评审。 [本周仓库导图](../00-primer.md#3-从请求入口找到本周在读的代码)

## 1. 从一次真实查询找到源码入口

假设 `tickets` 使用默认的稠密向量、Euclid 距离，已为 `tenant` 和整数 `day` 建立 payload 索引。向 `POST /collections/tickets/points/query` 提交下面的请求。复现时保持数据、向量、过滤和 `limit` 一致，再用 `params.exact: true` 取参考结果。把两次响应中的 ID 并排记录，先确认工单是否仍在查询的合法集合内。 [Query API](https://api.qdrant.tech/v-1-15-x/api-reference/search/query-points)

```json
{
  "query": [0.0],
  "filter": {
    "must": [
      {"key": "tenant", "match": {"value": "A"}},
      {"key": "day", "range": {"gte": 2, "lt": 3}}
    ]
  },
  "params": {"hnsw_ef": 8},
  "limit": 1
}
```

```mermaid
flowchart TD
    API["Actix query_points · 请求、超时、shard 选择"] --> TOC["TableOfContent · 按名称取 collection"]
    TOC --> COL["Collection · 并发请求所选 shard"]
    COL --> LS["LocalShard · 计划中的向量搜索"]
    LS --> SS["SegmentsSearcher · 段句柄与阻塞任务"]
    SS --> I["Segment · 向量索引与 payload"]
    I --> |小基数 / exact| P["扫描符合条件的向量"]
    I --> |大基数| G["过滤、评分、候选入队"]
    P --> M["段级合并 · 候选 ID、版本、分数"]
    G --> M
    M --> C["Collection · shard 级合并、offset、limit"]
```

| 源码检查点 | 读这一层时记录什么 |
|---|---|
| `query_points` → `TableOfContent::query_batch` | Actix 转换请求、检查 Strict Mode 并传递 shard 选择器、读取一致性和超时。TOC 根据路径中的名称查找 collection。此时用请求内容核对租户和时间范围。 [REST 入口](https://github.com/qdrant/qdrant/blob/v1.15.0/src/actix/api/query_api.rs#L27) · [TOC 分发](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/storage/src/content_manager/toc/point_ops.rs#L349) |
| `Collection::batch_query_shards_concurrently` → `do_query_batch_impl` | Collection 选择 shard、并发收集返回值，再由 `merge_intermediate_results_from_shards` 和 `intermediates_to_final_list` 拼出响应。排查时先确认预期的 shard 是否参加查询。 [shard 分发](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection/query.rs#L147) · [结果汇总](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection/query.rs#L285) |
| `LocalShard::do_planned_query` → `LocalShard::do_search` | LocalShard 把已有计划里的 `searches` 打包成 `CoreSearchRequestBatch`。搜索沿 `do_search` 到 `SegmentsSearcher`，超时和搜索运行时也随调用传入。 [计划执行](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/shards/local_shard/query.rs#L58) · [本地搜索](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/shards/local_shard/search.rs#L126) |
| `SegmentsSearcher::search` → `execute_batch_search` | 搜索器从 holder 中取得段句柄，把段和请求的引用交给阻塞任务。执行批次时持目标段的读锁，把向量名、filter、`top` 和 params 交给 `search_batch`。这就是检查请求有没有传丢、目标点在哪个段搜索的地方。 [并发任务](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/segments_searcher.rs#L243) · [段内调用](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/segments_searcher.rs#L707) |
| `HNSWIndex::search` → scorer 与候选队列 | 段持有自己的向量存储与 payload 索引。打开 `exact` 时用扫描并禁用量化。普通过滤请求以该段可用向量调整后的基数区间选路。上界低于阈值扫描，下界高于阈值走图，其他情况用采样估计。 [选路与计时分支](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/hnsw.rs#L1241) |
| `process_search_result_step1` → `BatchResultAggregator` | 先从各段交来的候选登记同 ID 的最大版本，再丢较老的候选并排名。段级合并发生在一个 shard 内。若目标 ID 在它的输入里就缺失，继续往该段的过滤、评分、入队或局部截断追。 [合并调用点](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/segments_searcher.rs#L87) · [版本与排名](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/search_result_aggregator.rs#L60) |

在代码上给三个位置做标记。第一处是图搜索入口按 `max(top, ef)` 设置底层宽度的地方。第二处是 `FilteredScorer::score_points` 调 `retain` 剔除已删除或不满足过滤条件的点。第三处是 `SearchContext::process_candidate`，只有被有界近邻队列接纳的点才进待扩展队列。判断一个桥接点消失在哪个位置，比只看最终 Recall 更接近改动点。 [底层搜索宽度](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/graph_layers.rs#L247) · [评分前过滤](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/point_scorer.rs#L151) · [候选入队](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/search_context.rs#L30)

## 2. 六个机制怎样约束同一条链路

| 机制 | 在这次排查中的用法 | 对合并结果的约束 |
|---|---|---|
| [Day 01 精确 Top-K](../day-001-exact-top-k/README.md) | 在同一快照和过滤范围内逐项评分 | 给 Recall 提供分母，过滤一变就重算参考 |
| [Day 02 图搜索](../day-002-hnsw-graph-search/README.md) | 从入口逐步展开邻居 | 真近邻能否被评分依赖入口、连接和队列 |
| [Day 03 搜索预算](../day-003-hnsw-search-budget/README.md) | 只改 `ef`，对照评分和展开序列 | 合格邻居可以被评分后淘汰，其后继可能从未被访问 |
| [Day 04 Payload 过滤](../day-004-payload-filtering/README.md) | 对照段内基数、选路与合法 ID | 定义精确基线的范围，也改变图搜索可扩展的邻居 |
| [Day 05 量化重排](../day-005-quantization-rescore/README.md) | 若目标已评分，再检查它是否进入重排候选池 | 原向量重排只对收到的候选生效 |
| [Day 06 段生命周期](../day-006-segment-lifecycle/README.md) | 核对参与查询的段、删除与候选版本 | 旧版本分数再好也不能压过已观察到的新版本 |

## 3. 组合实验

实验用一个逻辑 shard 和两个段。段彼此没有重复 ID。查询向量为 `0`，取平方距离最小的一个点。窄、宽两个时间范围均限定租户 A。对照精确分支时，共用搜索入口、数据和过滤。可以单独测试局部候选，最后再检查合并顺序。若段内分数相等，实验按较小的全局 ID 排先。

| 段 | ID | 向量 | 距离平方 | 租户 | day |
|---|---|---|---|---|---|
| base | 0 | 4 | 16 | A | 2 |
| base | 1 | 6 | 36 | A | 1 |
| base | 2 | 1 | 1 | A | 2 |
| base | 3 | 9 | 81 | A | 1 |
| delta | 4 | 2 | 4 | A | 2 |
| delta | 5 | 0.5 | 0.25 | B | 2 |

```text
base  单层图，入口 0 ── 1 ── 2 ── 3
delta 无图索引，直接扫描合格点
```

宽条件是 `[1,3)`，窄条件是 `[2,3)`。实验的扫描阈值设为 3 个点，两个条件分别让 base 的估计区间为 `[4,4]` 和 `[2,2]`。base 可以自动选路，delta 固定扫描。 `eligible` 是满足过滤的 ID，`scored` 按实际评分顺序记录 ID，`expanded` 记录图中已从队列取出并检查邻居的 ID。`local_top1` 是交给合并器的那个点。两段均无合法点时返回空，不定义 Recall@1。

[组合搜索](code/search_lab.cpp) 直接复用 Day 02 的图搜索和 Day 04 的 payload 索引，[场景与断言](code/scenarios.cpp) 固定数据和期望。实验在查询开始时复制单层邻接表并去掉不合格的目标边；Qdrant 在遍历时通过 scorer 过滤邻居，还可能使用多级入口和额外的 payload 图边。`force_graph` 是本实验的诊断开关，用来保持图路径做对照。实验在估计区间跨阈值时使用扫描，真实 Qdrant 会采样。这里只测固定快照中的评分与选择，评分次数不包含邻接表复制、payload 索引访问和 I/O。 [上游邻居展开](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/graph_layers.rs#L58) · [上游选路](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/hnsw.rs#L1303)

在本课目录执行以下任一命令。

**Windows PowerShell（Python 3、CMake、Ninja、GCC）**

```powershell
@'
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

source = Path.cwd() / 'code'
with TemporaryDirectory(prefix='archdesign-day007-') as build:
    run(['cmake', '-S', str(source), '-B', build, '-G', 'Ninja',
         '-DCMAKE_BUILD_TYPE=Release'], check=True)
    run(['cmake', '--build', build], check=True)
    run(['ctest', '--test-dir', build, '--output-on-failure'], check=True)
    run([str(Path(build) / 'vector_search_lab.exe'), 'all'], check=True)
'@ | python -
```

**Linux / WSL（Bash、CMake、C++20 编译器）**

```bash
(
    set -eu
    build=$(mktemp -d "${TMPDIR:-/tmp}/archdesign-day007-XXXXXX")
    trap 'cmake -E remove_directory "$build"' EXIT
    cmake -S code -B "$build" -DCMAKE_BUILD_TYPE=Release
    cmake --build "$build"
    ctest --test-dir "$build" --output-on-failure
    "$build/vector_search_lab" all
)
```

## 4. 两种召回退化怎样定位

先遮住结果表。手算宽条件下 `ef=1` 时为什么点 1 已经评分、仍然无法扩展。再算窄条件下 `ef=8` 时，点 2 是否还在合法集合里、从入口是否可达。两轮请求都应返回一条合法工单。若仅看 HTTP 状态和条数，这两个故障会表现得一样。

| 实际运行 | base 路径 | base 评分 / 展开 | base 首位 | 合并首位 | Recall@1 | 两段评分次数 |
|---|---|---|---:|---:|---:|---:|
| 宽条件，精确 | 扫描 | `1,3,0,2` / — | 2 | 2 | 1 | 5 |
| 宽条件，自适应 `ef=1` | 图 | `0,1` / `0` | 0 | 4 | 0 | 3 |
| 宽条件，自适应 `ef=2` | 图 | `0,1,2,3` / `0,1,2` | 2 | 2 | 1 | 5 |
| 窄条件，强制图 `ef=8` | 图 | `0` / `0` | 0 | 4 | 0 | 2 |
| 窄条件，自适应 `ef=8` | 扫描 | `0,2` / — | 2 | 2 | 1 | 3 |

Windows（GCC 15.2）和 WSL Ubuntu（GCC 13.3）均通过 3 个 CTest 并得到相同输出。两种窄条件路径都以窄条件下的精确 `top1=2` 为参照。上游 Rust 路径和测试按 v1.15.0 阅读，本表的数据来自 C++ 实验。

### 故障一 · 合法桥接点在评分后落选

`ef=1` 时 base 的近邻槽里已经放了点 0，距离平方是 16。点 1 合法，评分得到 36，未挤进候选集合。点 2 从未被评分。delta 的合法首位点 4 以距离平方 4 赢过 base 的点 0，合并结果仍有一条。保持宽条件，把 `ef` 调到 2，点 1 有空位入队并在下一步展开，找回点 2。这个对照多评分了 2 次。上游从 `process_candidate` 检查队列接纳，再回到调用者确认传入的 `top` 和 `ef`。 [图内入队](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/search_context.rs#L30)

### 故障二 · 合法目标仍在，通路已被过滤掉

窄条件的 base 仍有点 0 和点 2。点 1 的日期被排除，单层图里从 0 到 2 的通路消失。保持两个条件都强制走图、`ef=8`，宽条件能找到点 2，窄条件只能评分点 0。诊断时先看 `eligible` 和 `scored`，再从源码的 `score_points` 追到过滤上下文。恢复自适应计划后，base 因为上界 2 小于阈值 3，直接扫描两个合法点。与强制图相比只多评分 1 次。 [过滤上下文](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/point_scorer.rs#L151) · [扫描分支](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/hnsw.rs#L1327)

在上游查观测入口时，可以在 `HNSWIndex::search` 找 `exact_filtered`、`small_cardinality` 和 `large_cardinality` 的计时分支。要定位某条请求在哪个段丢了目标，需在开发环境对该请求检查段和候选 ID。默认计时聚合提供路径执行的观测入口，实验中的逐点轨迹由本课程序显式输出。 [过滤选路计时](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/hnsw.rs#L1303)

## 5. 从上游测试决定把回归写在哪里

在 `segments_searcher.rs` 读 `test_segments_search_sampling`。它用两个随机段、同一批查询和同一个 holder，只切换段级 `sampling_enabled`。两个查询的 `limit` 分别是 150 和 50。测试检查两路结果深度，并逐项比较第一个查询的分数。同分可以来自不同 ID。沿 `execute_batch_search` 找到段级 `sampling_limit`，再读 `process_search_result_step1` 怎样用段末位分数和合并下界决定是否补搜。这里的采样调节每段取回多少条，Day 04 的基数采样决定一个段走扫描还是走图。 [上游测试](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/segments_searcher.rs#L873) · [段内取回上限](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/segments_searcher.rs#L720) · [补搜判断](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/collection/src/collection_manager/segments_searcher.rs#L87)

**评审题。** 有人提出把扫描路径里的过滤提到响应阶段，先在每个段做无过滤 Top-1，再用统一入口丢掉不合格的点。用实验中的 delta 段审查这项改动。

1. 写出 delta 的两个距离。无过滤 Top-1 为点 5。最终丢弃点 5 后，本应上报的点 4 已不在候选里。
2. 找最小改动点。delta 对应无图段，先看 `PlainVectorIndex::search` 如何用 `query_points` 取出合法 ID，再交给向量 scorer。若问题出现在已有 HNSW 索引的段走扫描时，查 `HNSWIndex::search_vectors_plain` 的同一边界。段级断言应检查 delta 返回点 4，并且没有点 5。 [PlainVectorIndex](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/plain_vector_index.rs#L77) · [HNSW 扫描路径](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/hnsw.rs#L1074)
3. 再写调用链测试。固定向量、过滤和 `limit`，检查精确与自适应路径。只断言合并首位为点 2 会漏掉 delta 回归，因为 base 的合法点 2 就足以让总结果正确。可以另外限定测试数据让合法首位来自 delta，或在段级断言候选完整。上游的段级采样测试可以作为结构参考，它当前的请求 `filter: None`，需要补一个带过滤的用例。

## 6. 模式卡片与自测

| 做法 | 能回答什么 | 使用条件 |
|---|---|---|
| 同条件精确对照 | 目标点是否确实应该进入 Top-K | 固定快照、过滤、度量和 K，明确并列分数规则 |
| 段内选择与段外合并 | ID 在进入合并器前是否已经丢失 | 记录段身份、局部候选，重复 ID 时同时记录版本 |
| 搜索阶段的最小轨迹 | 点在哪个阶段被排除 | 小规模复现中同时记录合法、评分、展开、局部输出 |
| 只修改一个变量 | 改的是候选预算、合法范围，还是排序规则 | 固定图和请求，强制路径只用于隔离诊断 |

- **基础练习**。回答两次返回点 4 分别缺哪一步，指到上游 scorer 或队列的一个具体函数。把窄条件的合格 ID 和图中可达 ID 各写一行。
- **进阶练习**。给 base 加一条 `0↔2` 的边，再跑窄条件图搜索。更新针对新图的断言。比较修复前后的评分序列，并说明真实项目中谁构建额外图边、索引构建的工作量怎样变化。 [扩展阅读](../day-004-payload-filtering/README.md)
- **自测**。为什么段级补搜有机会恢复局部取回数量不足造成的漏失？若点 2 在同一过滤图路径下从来不可达，单纯取消取回上限有何结果？先指出两个不同的截断位置，再回到源码验证。

## 7. 迁移清单与下周预习

- [ ] 为会截断候选的接口写清过滤和截断的顺序、局部结果输入与合并规则。
- [ ] 为一条固定请求保存精确参照，至少准备一个合法目标被裁掉的大样本和一个值得走扫描的小样本。
- [ ] 记录能区分故障的最小数据。先留局部候选 ID 与选择的路径，再决定需要怎样的计时或计数。修复验收同时检查合规性、最终召回和局部路径；回退时重新跑同一组请求。

Day 08 转向 NGINX 的 master、worker 和配置重载。先读 HUP 的处理说明，画出新配置通过和失败时两代 worker 的状态，再追问旧请求由谁负责跑完。 [NGINX 官方进程控制说明](https://nginx.org/en/docs/control.html)
