---
day: "05"
title: "量化与重排"
tool: "Qdrant v1.15.0"
source:
  - "lib/quantization/src/encoded_vectors_u8.rs: EncodedVectorsU8::encode, f32_to_u8"
  - "lib/segment/src/index/hnsw_index/hnsw.rs: search_with_graph, get_oversampled_top, postprocess_search_result"
  - "lib/segment/src/vector_storage/quantized/quantized_vectors.rs: default_rescoring"
patterns:
  - "粗排候选与精排结果分开计量"
  - "用有损编码换更小的评分表示"
  - "候选覆盖率约束重排能恢复多少结果"
  - "单独组织热编码和原始向量的读取"
prerequisites:
  - "Day 01 精确 Top-K 与 Recall@K"
  - "Day 03 返回条数和 HNSW 查询宽度"
  - "Day 04 候选资格与路由分支"
estimated_minutes: 110
primary_language: "C++20"
secondary_language: "Rust"
---

# Day 05 · 量化与重排

> 量化决定粗排怎样看距离。重排用原始向量改正池内顺序，能恢复多少近邻取决于候选池覆盖了谁。

## 0. 本次问题

一个工单库有 100 万条 768 维向量。只算 `float32` 原始数值，每条 3,072 B。每维用一个字节保存量化编码时，编码部分每条为 768 B，百万条约少 2.15 GiB 的数值表示。启用重排的服务仍需保留原始向量，实际资源还包括编码元数据、索引边、对齐和原始向量的驻留方式。

监控发现，换量化评分后热门查询仍能找对，多条近邻分数接近的查询却漏了一条。用一组能手算的点，把问题拆开。

1. 两个精确距离不同的点，为什么会在编码空间里同分或交换顺序？
2. 候选池够大却仍漏召回时，能否只打开 `rescore` 就恢复结果？
3. 打开 `rescore` 后还有近邻找不到，怎样区分候选宽度和校准区间的影响？
4. Qdrant 里的 `hnsw_ef`、`oversampling` 与最终 `top` 分别作用在哪一步？

## 0.5 先算一次近邻翻转

查询为 `(0,0)`。点 `0=(0.55,0)` 的平方距离为 0.3025，点 `2=(0.45,0.45)` 的为 0.405，所以原始空间里点 0 更近。将每维舍入到步长为 1 的网格后，点 0 变为 `(1,0)`，点 2 变为 `(0,0)`。编码看见的顺序翻转了。

假设粗排前二只取到 `[1,2]`，精排只能给点 1、2 重新计算距离。若先扩大候选池，把点 0 保留下来，再按原始距离排序，就有机会恢复真正的前二。

## 1. 设计背景与约束

### 1.1 标量量化的两种误差

本课使用同一对上下界 `lo`、`hi` 和最大编码值 `L`。单个标量先截到范围内，再线性映射并舍入。

```text
step = (hi - lo) / L
code(x) = round((clamp(x, lo, hi) - lo) / step)
representative(c) = lo + c × step
```

区间内只有有限个编码，落在同一格的值共享一个代表值。舍入时每维的误差最多为半个步长。区间外的值被夹到边界，错误可能远大于半步，同方向的多个候选会同时饱和为同一个编码。固定 `L` 时，减小区间可以提高区间内的分辨率，也会让更多离群值饱和。

Qdrant 的 scalar `int8` 使用字节编码浮点向量，支持用 `quantile` 选择编码区间。固定版本的 `EncodedVectorsU8::encode` 先求缩放和偏移，可选用分位区间重新计算这些参数。`f32_to_u8` 在归一化之后限制编码范围再转换为 `u8`。本课用 5 个编码的普通舍入网格方便操作，查询与点均按同一尺度编码。上游有自己的编码公式和针对距离度量的评分实现。[量化配置](https://qdrant.tech/documentation/manage-data/quantization/) · [Qdrant v1.15.0 标量编码](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/quantization/src/encoded_vectors_u8.rs)

### 1.2 对原始向量的访问有自己的代价

编码可提高热点评分数据的紧凑程度。粗排后是否读取原始向量，以及读取多少条，由候选宽度和重排共同决定。当原始向量存放在磁盘上时，原始评分的一部分成本可能来自读取，尤其是候选分散、缓存未命中时。应该分别记录编码评分数量、重排数量和实际读 I/O，再连到延迟。[Qdrant 重排与过采样文档](https://qdrant.tech/documentation/manage-data/quantization/)

## 2. 数据流与召回口径

```mermaid
flowchart LR
    Q[向量和过滤条件] --> A[用编码评分选出 B 个候选]
    A --> D{启用重排}
    D -->|启用| R[按候选 ID 读取原始向量并重新评分]
    D -->|停用| K[截取前 K 个结果]
    R --> K
    Q --> X[同条件精确扫描，产生参考集合]
    X --> C[比较候选覆盖与最终召回]
    A --> C
    K --> C
```

设 `E` 是用相同过滤条件和度量得到的精确 Top-K，`C` 是粗排留下的候选集合，`F` 是最终返回的结果 ID 集合。候选覆盖率为 `|E ∩ C| / |E|`，最终 Recall@K 为 `|E ∩ F| / |E|`。只要最终结果取自候选池，`F` 就是 `C` 的子集，候选覆盖率自然是最终召回的上限。

在本课实验中，精排使用和全量参考完全相同的距离及同分规则，数据在一次查询期间固定。此时池中每个属于真实前 K 的点仍能进入最终前 K，纯重排后的召回等于池的覆盖。不开重排时，候选池含有正确点也可能按近似分排在最终截断以外。

| 观察 | 先检查的阶段 | 能验证什么 |
|---|---|---|
| 候选覆盖 1.00，最终召回 0.50 | 最终截断和重排 | 正确点已在池里，只是编码排名压在截断之后 |
| 候选覆盖 0.50，重排后召回仍为 0.50 | 粗排 | 失去的正确点未进入池，先看候选深度、搜索宽度和编码质量 |
| 保持候选深度，调整区间后覆盖升高 | 量化校准 | 同样的候选成本下，编码能区分更多与查询相关的点 |

## 3. Qdrant v1.15.0 源码关键路径

跟踪一个稠密向量的 HNSW 查询。假设 segment 已有量化存储，且本次路由进入图路径。记录传入图搜索的 `top`，跟踪候选 ID 如何传给原始 scorer。

### 3.1 确定候选评分使用哪套存储

`HNSWIndex::search_with_graph` 从查询读 `hnsw_ef`，构造带过滤上下文的 scorer。`is_quantized_search` 检查量化存储是否存在，以及查询有没有设置 `quantization.ignore`。判断通过时，第一个 scorer 加入量化存储。沿 Day 04 的路径，候选仍要通过删除和 payload 条件检查。[图查询入口](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/hnsw.rs#L923) · [量化 scorer 选择](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/hnsw.rs#L1131)

### 3.2 把 `oversampling` 转成候选数量

`get_oversampled_top` 在量化生效且倍数大于 1 时，用 `oversampling × top` 计算候选数量，并把正数转换为整数。其它情况下沿用 `top`。这一段输出是**内部段查询**要从图搜索取出的候选条数。传给 `GraphLayers::search` 后，会像 Day 03 一样用 `max(候选条数, ef)` 作为底层入围宽度。

举例，段内 `top=20`、`oversampling=2.5`、`ef=32` 时，候选目标为 50，底层宽度至少 50，最终仍截回 20 个结果。若要比较两档过采样各自的精排代价，可以固定一个覆盖两档候选目标的 `hnsw_ef`，避免比较时连底层入围宽度都跟着变。[候选扩展](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/hnsw.rs#L1162) · [图内宽度](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/graph_layers.rs#L247)

### 3.3 只给已返回的候选 ID 重新打分

`postprocess_search_result` 用 `quantization.rescore` 覆盖量化类型的默认设置。v1.15.0 的 `default_rescoring()` 对单向量二值存储默认为真，scalar 存储在该版本中需要显式打开。重排启用时，新 scorer 只带原始向量存储，拿粗排结果中的 `idx` 重新评分，再按新分数排序并截取原始 `top`。精排的输入固定为这批候选 ID，因此最终召回受粗排覆盖约束。[重排与截取](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/hnsw.rs#L1182) · [默认重排策略](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/vector_storage/quantized/quantized_vectors.rs#L137) · [查询参数定义](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/types.rs#L436)

### 3.4 给对照请求选正确的基线

`quantization.ignore=true` 让命中的图路径用原始评分，适合区分量化因素与 HNSW 的探索因素。需要 Day 01 的完全参考时开 `exact=true`。在该版本中，这会切到扫描并忽略量化。对照时固定过滤、度量、同分规则和结果数。[精确扫描分支](https://github.com/qdrant/qdrant/blob/v1.15.0/lib/segment/src/index/hnsw_index/hnsw.rs#L1253) · [召回率评估](https://qdrant.tech/documentation/tutorials-search-engineering/ann-recall/)

## 4. 可迁移的设计技巧

| 技巧 | 收益 | 成本与边界 |
|---|---|---|
| 保留紧凑表示与原始数据 | 粗排可多看一些点，重要候选再读取高精度数据 | 需要配套保存两份表示和它们的 ID 对应关系 |
| 在候选截断前比较覆盖率 | 能定位真正的近邻在哪一阶段被淘汰 | 需要有精确基线，也要观测候选池的 ID |
| 用过采样调大候选池 | 粗排顺序不准时，可给精排更多机会 | 池越大，原始评分和潜在 I/O 开销越大 |
| 校准区间和候选宽度分别评估 | 可区分饱和失真和候选空间不足 | 校准依赖数据分布，变更编码配置还要考虑重建成本 |
| 显式记录重排参数 | 固定不同版本与量化类型下的验证条件 | 必须同时记录执行路径、候选数量和原始数据驻留方式 |

## 5. 反例与边界

**只开 `rescore`，维持 `B=K`。** 若正确的 ID 已在粗排截断时丢掉，精排结果里也不会有它。先看同一参考的候选覆盖，再决定是否扩大候选或改编码。

**把候选池翻倍就认为质量会持续翻倍。** 候选已经覆盖全部真实结果时，继续扩大只增加原始评分。下面 `B=6` 比 `B=4` 多做 2 次原始评分，返回相同。

**仅按常见数据校准，遗漏出界查询。** 一批不同原始值可能被截为最大编码，粗排随后只能靠分数之外的顺序打破平局。校准要看饱和比例，质量评估也要分别看常见查询、离群查询和近邻密集的查询。

## 6. C++20 实验

### 6.1 固定数据与对照组

第一组查询固定为 `(0,0)`，`K=2`。编码使用 `[-2,2]` 与 `0…4`，步长为 1。编码的平方距离按整数格数计算。各轴步长相同，比较格数顺序等价于比较代表值的平方 L2。

| ID | 原坐标 | 原始平方距离 | 编码平方距离 |
|---:|---|---:|---:|
| 0 | `(0.55,0)` | 0.3025 | 1 |
| 1 | `(0.49,0.49)` | 0.4802 | 0 |
| 2 | `(0.45,0.45)` | 0.4050 | 0 |
| 3 | `(0.49,-0.49)` | 0.4802 | 0 |
| 4 | `(1.3,0.1)` | 1.7000 | 1 |
| 5 | `(-1.6,0.1)` | 2.5700 | 4 |

各阶段同分按 ID 从小到大。实验对编码全量打分，再对候选重排，便于隔离量化排序和池截断的影响。精确参考与原始重排都复用 [Day 01 的 Top-K 实现](../day-001-exact-top-k/code/top_k.cpp)。计数分别统计编码评分与原始评分，精确参考的评分不计入近似这两阶段。

| 文件 | 职责 |
|---|---|
| `code/scalar_index.hpp` 与 `code/scalar_index.cpp` | 区间校准、编码评分、候选截取与原始重排 |
| `code/quantization_lab.cpp` | 搭建舍入与饱和数据，输出候选池、最终结果和评分次数 |
| `code/main.cpp` | 分发 CTest 的三个实验场景 |
| Day 01 `top_k.cpp` | 全量精确基线、有界堆重排与召回率计算 |

运行前先记下三个预测。`B=4` 但关掉重排时，点 0 能进最终结果吗？打开重排以后，`B=3` 比 `B=2` 能找回更多正确点吗？当原始结果落在饱和区时，仅调整校准范围能否改变同样宽度下的结果？

### 6.2 运行

从仓库根目录运行。Windows 用 Python 3 和 Ninja 在系统临时目录构建。

```powershell
@'
from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess

source = Path('step2/week-01-qdrant/day-005-quantization-rescore/code').resolve(strict=True)
with TemporaryDirectory(prefix='archdesign-day005-') as build:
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
    build_dir=$(mktemp -d -t archdesign-day005.XXXXXX)
    trap 'cmake -E remove_directory "$build_dir"' EXIT
    cmake -S step2/week-01-qdrant/day-005-quantization-rescore/code -B "$build_dir"
    cmake --build "$build_dir" --parallel 2
    ctest --test-dir "$build_dir" --output-on-failure -V
)
```

</details>

### 6.3 实测 A · 两个正解都已入池，重排改变结果

精确基线是 `[0,2]`。固定 `B=4` 时，粗排池 `[1,2,3,0]` 已经含有两个正解。直接截断得到 `[1,2]`，Recall@2 为 0.50。给池中 4 个候选读取原始向量并重排后，得到 `[0,2]`，Recall@2 为 1.00。量化评分次数在两次运行中均为 6。

### 6.4 实测 B · 多算原始分，收益取决于新增候选

固定启用重排，比较四档候选深度。

| `B` | 粗排池 | 池覆盖率 | 重排后结果 | 最终 Recall@2 | 原始评分次数 |
|---:|---|---:|---|---:|---:|
| 2 | `[1,2]` | 0.50 | `[2,1]` | 0.50 | 2 |
| 3 | `[1,2,3]` | 0.50 | `[2,1]` | 0.50 | 3 |
| 4 | `[1,2,3,0]` | 1.00 | `[0,2]` | 1.00 | 4 |
| 6 | `[1,2,3,0,4,5]` | 1.00 | `[0,2]` | 1.00 | 6 |

增加到 3 时只引入点 3，参考中的点 0 仍未进入。增加到 4 才引入点 0。池覆盖已经饱和时，进一步扩大只增加评分成本。表中的 4 只对应这组固定数据，实践中按自己的查询集测试覆盖与延迟。

### 6.5 实测 C · 保持候选深度，改变编码区间

查询为 `(5.2,0)`，`K=1`、`B=2`，点 0 到 4 的横坐标依次为 `2.1、3.1、5.1、7.5、0`。精确最近的 ID 是 2。

| 编码区间 | 步长 | 粗排池 | 重排后结果 | Recall@1 | 原始评分次数 |
|---|---:|---|---|---:|---:|
| `[-2,2]` | 1 | `[0,1]` | `[1]` | 0.00 | 2 |
| `[0,8]` | 2 | `[2,1]` | `[2]` | 1.00 | 2 |

窄区间把前四个点和查询的横坐标都夹成最大码，ID 0、1 赢了平局。宽区间让贴近查询的点 2 拿到对应编码，进入候选池。两次均进行 5 次编码评分和 2 次原始评分。这里扩大范围能解决饱和，步长也变粗，区间内的近距离区别可能损失更多。

2026-12-01 在 Windows 的 GCC 15.2 / Ninja 和 WSL Ubuntu 的 GCC 13.3 上各通过 **3/3**，两边的候选、召回和计数一致。两套验证使用了系统临时目录并已清理。

## 7. 如何迁移到自己的检索链路

- **接口**。单独提供粗排候选深度、是否重排、最终返回条数。多向量或分段合并时，记录每个阶段看到的实际 `top`。
- **测试**。以相同度量和过滤的全量结果作为基准。至少覆盖池内乱序、池外漏失和校准区间外的向量。
- **观测**。按查询分组记录粗排池覆盖率、重排后召回、原始向量读取数与延迟。看线上 p95 时也记录缓存和存储配置。
- **变更**。先固定图和查询参数验证量化，再固定编码扫描候选深度。对照饱和率和错误样本，决定是调区间、调候选池还是回到构图参数。

## 8. 练习

1. **基础**。加入一个比点 0 略远、同时仍被编码为 `(2,2)` 的点。预测点 0 会移到粗排第几位，再跑扫描验证。
2. **进阶**。保持饱和场景的窄区间，把 `B` 从 2 调到 3。比较召回和原始评分次数，解释它与扩大校准区间的差别。
3. **挑战**。用一个包含近邻密集区和离群区的查询集，固定编码数，比较多个区间的饱和率、池覆盖率和最终召回。再固定区间，单独改变候选深度。

## 9. 自测

<details>
<summary>查看答案</summary>

1. **为什么量化可能颠倒两个近邻的顺序？** 不同坐标会被舍入到同一个格点，精确距离各自受到不同的扰动。
2. **候选覆盖是 0.50，为什么原始重排不能做到 1.00？** 半数精确结果没有候选 ID，原始 scorer 没有机会评分这些点。
3. **`top=20`、`oversampling=2.5`、`hnsw_ef=32` 时图搜索的底层宽度至少多少？** 先把本次段内候选数扩大为 50，再取 `max(50,32)`，得到 50。
4. **区间放宽为什么仍需重测近邻密集区？** 编码数保持时，范围越宽步长越大，区间内的舍入误差可能上升。

</details>

## 10. 模式卡片

| 模式 | 解决的问题 | 成本与边界 |
|---|---|---|
| 有损粗排加原始重排 | 多数评分使用紧凑表示，少数候选用原始数据提高精度 | 保留原始数据，计划重排读取成本 |
| 候选覆盖与最终召回分开 | 区分漏候选和错排序 | 需要精确基线并记录候选池 |
| 校准范围与候选深度单独比较 | 找到饱和或候选不足带来的回退 | 每种改变都要用代表性查询重测 |

## 11. 下次预习

Day 06 读 Segment 与索引生命周期。今天假设同一份向量同时具有原始值、量化编码和索引里的 ID。先想一个点刚写入、刚被删除或处于两个 segment 之间的重建阶段时，读路径应在哪一层辨认可见版本，并从多个候选集合合并结果。[Qdrant 存储文档](https://qdrant.tech/documentation/manage-data/storage/)
