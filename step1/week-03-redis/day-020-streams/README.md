---
day: "20"
title: "Streams：消费者组与 PEL"
tool: "Redis 7.2 t_stream.c"
source:
  - "redis/src/t_stream.c：streamAppendItem、streamTrim、streamIterator、xaddCommand、xreadCommand"
  - "redis/src/t_stream.c：streamCreateCG、streamLookupCG、streamCreateConsumer、streamCreateNACK"
  - "redis/src/t_stream.c：xgroupCommand、xackCommand、xpendingCommand、xclaimCommand、xautoclaimCommand"
  - "redis/src/stream.h：stream、streamCG、streamConsumer、streamNACK"
  - "redis.conf：stream-node-max-entries、stream-node-max-bytes"
patterns:
  - "追加日志 + 逻辑 ID"
  - "消费者组游标（last_delivered_id）"
  - "PEL：已投递未确认"
  - "XACK 与重复投递"
  - "XCLAIM / XAUTOCLAIM 消息认领"
  - "MAXLEN/MINID 裁剪"
prerequisites:
  - "Day 19 Cluster：Streams 的 key 也受槽约束"
  - "Day 18 复制：Streams 的 XADD/XACK 也会进入复制流"
  - "基本消息队列语义：至少一次、幂等、消费者组"
estimated_minutes: 110
primary_language: "C++20"
secondary_language: "Rust"
---

# Day 20 · Streams：消费者组与 PEL

> **一句话结论**：Redis Streams 不是「带 ID 的 List」，而是**一条追加日志 + 每个消费者组的游标 + 一张已投递未确认的回执清单（PEL）**。XACK 之前，消息一直留在 PEL 里；消费者崩溃后，另一个消费者可以用 XAUTOCLAIM 接手——代价是至少一次投递，必须自己做幂等。

---

## 0. 本次问题

你有一个订单事件流，3 个消费者组成一个 group 处理：

- 消费者 A 处理到一半崩溃，订单消息还留在 PEL 里；消费者 B 怎么接手？
- 业务方问：「消息会不会重复？会不会丢？XACK 之后消息去哪了？」
- 流已经堆了 1000 万条，`XADD MAXLEN` 裁剪后，PEL 里还有被裁掉的 ID，`XPENDING` 为什么还能看到它们？

三个问题对应三组机制：

1. **Stream 的 ID 和日志**：`XADD` 的 ID 为什么必须递增？`XDEL`/`XTRIM` 删了消息，PEL 为什么不跟着删？
2. **消费者组和 PEL**：`XREADGROUP` 怎么记录「谁读到了哪」？`XACK` 到底删了什么？
3. **认领**：`XCLAIM` 和 `XAUTOCLAIM` 怎么判断「这条消息该由谁接手」？为什么至少一次？

本次要能画出两张图：**XADD → XREADGROUP → PEL → XACK** 的生命周期，和**消费者崩溃 → idle → XAUTOCLAIM** 的接手时序。

---

## 0.5 先建立直觉

### 一句话直觉

> **Stream 是一本按时间编号的流水账，消费者组是书签，PEL 是「已经发给某个人、但还没签字确认」的收据。**
>
> 服务员把一笔订单抄到账本第 `1000-0` 行，然后把副本递给厨师 A，并在收据夹里放一张「A 拿走了 1000-0」。A 做完喊一声「好了」（XACK），收据才撕掉。
>
> 如果 A 突然晕倒，收据还在夹子里；过了一段时间，厨师 B 看到这张收据已经放了 5 分钟，就可以把副本拿过来重做（XAUTOCLAIM）。代价是：A 可能其实已经做了一半——所以同一道菜可能被做两次，业务要能接受重复。

### 生活类比

| Redis Streams 里的东西 | 生活里的东西 | 为什么像 |
|---|---|---|
| Stream | 按时间编号的流水账 | 追加写，ID 递增 |
| ID `ms-seq` | 账本的行号 | 时间 + 同一毫秒内的序号 |
| `XADD` | 在账本末尾加一行 | 只允许更大的 ID |
| `XDEL` | 把某一行划掉 | 行号还在，但内容不可读 |
| `XTRIM` | 把最老的几页撕掉 | 只保留最近一段 |
| Consumer group | 一组共享书签的读者 | 组内分工，不重复读新消息 |
| `last_delivered_id` | 书签 | 下一条 `>` 从这里之后开始 |
| PEL | 收据夹 | 已投递、未签字确认 |
| `XACK` | 在收据上签字并撕掉 | 从 PEL 删除 |
| `XPENDING` | 查看收据夹 | 谁拿了、放了多久、投递了几次 |
| `XCLAIM` | 指定把某张收据转给某人 | 精确认领 |
| `XAUTOCLAIM` | 巡回收据夹，把超时的收据转给新人 | 游标扫描 + idle 过滤 |
| `NOACK` | 不放进收据夹 | 允许丢/不需要确认 |
| `XINFO GROUPS` | 看每个组的书签和积压 | lag / pending / consumers |

### 只需要记住三个词

1. **ID**：`<ms>-<seq>`，单调递增；它是日志位置，不是数组下标。
2. **PEL**：每条被 `XREADGROUP` 投递且未 `XACK` 的消息都在这里；它和 Stream 的删除是两套生命周期。
3. **认领**：`XCLAIM` 精确指定，`XAUTOCLAIM` 按 idle + cursor 扫描；认领只改变 owner，不保证消息没被处理过。

### 第一遍可以先跳过

- `t_stream.c` 的 rax + listpack 存储细节、`streamIterator` 的位运算；
- `XADD MAXLEN ~` 的近似裁剪、`LIMIT`；
- `XCLAIM` 的 `IDLE/TIME/RETRYCOUNT/FORCE` 全部组合；
- 本文第 6 节的 C++ 实现和基准代码。

第一遍只读：**0.5、1、2、4、5**，能画出「XADD → XREADGROUP → PEL → XACK」和「崩溃 → idle → XAUTOCLAIM」两条路径，就够了。

### Streams 和 Kafka 先摆在一起

```text
Kafka：
  分区日志 + offset；consumer group 的 offset 存在 __consumer_offsets
  消费进度是“提交 offset”；没有逐条 PEL（但有 in-flight 上限）
  重平衡时分区整体换 owner；重复通常来自未提交 offset

Redis Streams：
  单个 key 的日志 + 每个 group 的 last_delivered_id
  消费进度是“组游标 + 每条消息的 PEL 状态”
  消费者崩溃不会触发重平衡；用 XAUTOCLAIM 逐条认领
  天然至少一次；重复来自“处理了但没 XACK”
```

Redis Streams 更像「轻量级日志 + 每消费者组的回执清单」，不是 Kafka 的完整替代品。

---

## 1. 设计背景：约束从哪里来

### 1.1 为什么需要 Streams

List 也能做队列：`LPUSH` + `BRPOP`。但 List 有几个问题：

- 没有消息 ID，无法表达「我处理到哪」；
- 没有消费者组，多个消费者只能抢，不能分工；
- 没有 PEL，消费者崩溃后消息就丢了（或需要自己实现回执）；
- 不能按 ID 范围读历史，也不能方便地做「未确认消息」审计。

Streams 在 List 的基础上补了：

- 单调 ID；
- 消费者组 + 组游标；
- PEL + ACK；
- 按 ID 范围读、阻塞读、裁剪。

### 1.2 ID 为什么必须递增

`XADD` 的 ID 是日志位置。如果允许插入一个比最后一条更小的 ID，后面的范围查询、消费者组游标、PEL 排序都会乱。Redis 的规则：

```text
XADD mystream * field value        // 自动生成：当前 ms，seq 从 0 开始
XADD mystream 1700000000000-0 ...  // 显式 ID，必须 > 最后一条
```

同一毫秒内多次自动 ID：

```text
1700000000000-0
1700000000000-1
1700000000000-2
...
```

`0-0` 是保留的最小 ID，不能用于 `XADD`。

### 1.3 为什么需要 PEL

消费者组把「读」和「确认」拆开：

```text
XREADGROUP GROUP g c1 COUNT 1 STREAMS s >
  -> 返回消息 1000-0
  -> 同时在 group PEL 和 c1 的 PEL 里记录 1000-0

消费者处理业务
  -> 成功：XACK s g 1000-0   // 从两个 PEL 删除
  -> 失败/崩溃：不 ACK       // 1000-0 留在 PEL，等别人接手
```

如果没有 PEL，`XREADGROUP` 返回消息后就把组游标往前推，消费者崩溃时这条消息再也没有「未确认」的记录，只能靠业务自己补偿。

### 1.4 为什么 XDEL/XTRIM 不删 PEL

这是最常见的误解：

```text
XDEL s 1000-0       // 删除 Stream 里的消息
XPENDING s g        // 1000-0 仍然在 PEL 里！
```

原因：PEL 记录的是「这条消息曾被投递给谁、投递了几次」，它和 Stream 的内容是两套生命周期。`XDEL` 只删日志项，不改变「消费者还没确认」的事实；否则消费者崩溃后，你连「它欠了哪条消息」都不知道。

但这也带来「僵尸 PEL」：Stream 里已经没有这条消息，PEL 里还挂着。Redis 7 的 `XAUTOCLAIM` 会扫描 PEL，发现流项不存在时把 NACK 删掉，并在返回值的第三部分列出 deleted IDs。`XPENDING` 仍会显示它们，直到被清理。

### 1.5 为什么至少一次，不是恰好一次

消费者可能：

1. 收到消息；
2. 执行业务（写数据库、发邮件）；
3. 在 `XACK` 之前崩溃。

这时 PEL 里还有这条消息，另一个消费者会重新认领并再次执行。Redis 不会知道「业务是否已经成功」，所以只能保证**至少一次**。要接近「恰好一次」，需要业务侧幂等：

- 消息带业务唯一键，消费端用唯一索引/去重表；
- 或者用事务性 Outbox + 幂等消费（Day 27 会讲）。

### 1.6 关键约束

| 约束 | 具体表现 | 对设计的影响 |
|---|---|---|
| 顺序 | 同一 Stream 内按 ID 递增 | ID 必须单调；消费者组游标只能往前 |
| 内存 | Stream 会无限增长 | `MAXLEN`/`MINID` 裁剪；PEL 额外占内存 |
| 可靠性 | 消费者会崩溃 | PEL + ACK + 认领 |
| 重复 | 处理成功但未 ACK | 至少一次；业务幂等 |
| 多消费者 | 组内分工 | `XREADGROUP` 用组游标分配新消息 |
| 阻塞 | 没消息时不能忙等 | `XREAD BLOCK` / `XREADGROUP BLOCK` |
| 集群 | Stream 是一个 key | 受 hash slot 约束；多 key 要同槽 |

### 1.7 三个真实失败模式

**失败模式 1：只 `XREADGROUP` 不 `XACK`。**

PEL 越积越大，`XPENDING` 显示几百万条；内存上涨；消费者重启后读到大量历史 pending。很多人以为「读完就自动确认」，其实不是。

**失败模式 2：消费者崩溃后没人认领。**

PEL 里的消息一直挂着，`XINFO GROUPS` 的 pending 不降；业务以为「消息丢了」，其实是「没人接手」。需要监控 PEL 的最老 idle，并定期 `XAUTOCLAIM`。

**失败模式 3：把 XACK 放在业务事务之外。**

业务写库成功，进程在 `XACK` 前崩溃；消息被重新投递，业务重复执行。正确做法是让「业务写入 + 去重记录」在同一个本地事务里，再 `XACK`；或者接受重复并做幂等。

---

## 2. 架构与数据流

### 2.1 组件图

```mermaid
flowchart LR
    P[Producer] -->|XADD| S[(Stream: ID -> fields)]
    S --> G1[Consumer Group A]
    S --> G2[Consumer Group B]
    G1 --> C1[Consumer A1]
    G1 --> C2[Consumer A2]
    G2 --> C3[Consumer B1]
    C1 -->|XREADGROUP| PEL1[(Group PEL)]
    C1 -->|XACK| PEL1
    PEL1 -->|XAUTOCLAIM| C2
    S -.XDEL/XTRIM.-> T[日志项被删]
    T -.PEL 仍保留.-> PEL1
```

### 2.2 消息生命周期

```mermaid
sequenceDiagram
    participant P as Producer
    participant S as Stream
    participant G as Group g
    participant C1 as Consumer c1
    participant C2 as Consumer c2
    P->>S: XADD s * order 1001
    S-->>P: 1700000000000-0
    C1->>G: XREADGROUP GROUP g c1 STREAMS s >
    G->>S: 读 last_delivered 之后
    S-->>G: 1700000000000-0
    G->>G: 写入 group PEL + c1 PEL
    G-->>C1: entry
    Note over C1: 处理业务...
    C1->>G: XACK s g 1700000000000-0
    G->>G: 删除两个 PEL 条目
    Note over C1: 如果这里崩溃，PEL 仍在
    C2->>G: XAUTOCLAIM s g c2 5000 0-0
    G->>G: idle >= 5000 -> 转给 c2
    G-->>C2: entry（delivery_count+1）
```

### 2.3 PEL 的两层结构

Redis 的 PEL 有两层：

```text
group->pel:        ID -> NACK { delivery_time, delivery_count, consumer }
consumer->pel:     ID -> 同一个 NACK（共享指针）
```

为什么两层？

- `XPENDING s g` 看全组；
- `XPENDING s g - + 10 c1` 只看 c1；
- `XACK` 要同时从两层删除；
- `XCLAIM` 要先把 NACK 从旧 consumer 的 PEL 移除，再插入新 consumer 的 PEL。

本课实现用「全局 PEL + consumer 的 ID 集合」表达同一个关系。

### 2.4 消费者组的游标

```text
group.last_delivered_id = 1000-0
XREADGROUP ... >   -> 从 > 1000-0 开始，返回 1000-1、1000-2...
                    并把 last_delivered_id 推进到最后一条
XREADGROUP ... 0   -> 不读新消息，返回当前 consumer 的 pending 历史
```

注意：`>` 和 `0` 是两种完全不同的读法。`>` 是「给我新消息」，`0` 是「把我欠的旧消息再给我看看」。

### 2.5 认领的两种方式

```text
XCLAIM s g c2 5000 1000-0
  精确指定 ID；只处理这些 ID；支持 FORCE/JUSTID/IDLE/TIME/RETRYCOUNT。

XAUTOCLAIM s g c2 5000 0-0 COUNT 100
  从 cursor（0-0）开始扫描 PEL；把 idle >= 5000 的消息转给 c2；
  返回 [next-cursor, claimed-entries, deleted-ids]。
```

`XAUTOCLAIM` 是 Redis 6.2 引入的，用来替代「自己 `XPENDING` 再逐条 `XCLAIM`」的样板代码。它一次扫描多个 PEL 条目，适合做「消费者崩溃后的自动接手」。

### 2.6 关键对象

| 对象 | 职责 | 生命周期 |
|---|---|---|
| `stream` | rax + listpack 保存日志 | key 生命周期 |
| `stream->last_id` | 最后一条消息 ID | 随 XADD |
| `stream->entries_added` | 历史总写入数 | 只增 |
| `streamCG` | 消费者组：last_id、PEL、consumers | 组生命周期 |
| `streamConsumer` | 消费者：seen/active time、本地 PEL | 消费者生命周期 |
| `streamNACK` | 一条 pending：delivery_time/count/consumer | 投递到 XACK |
| `group->pel` | 全局 PEL | 组生命周期 |
| `consumer->pel` | 本地 PEL（共享 NACK） | 消费者生命周期 |

### 2.7 五条不变量

1. **Stream ID 严格递增。** 新 ID 必须大于最后一条。
2. **`>` 只读 last_delivered 之后的新消息。** 不会重复投递历史。
3. **未 ACK 的消息一定在 PEL。** 除非用了 `NOACK`。
4. **XACK 同时从 group PEL 和 consumer PEL 删除。** 只删一层会留下幽灵。
5. **XDEL/XTRIM 不改变 PEL。** PEL 的清理是 XACK 或 XAUTOCLAIM 的职责。

---

## 3. 源码关键路径（Redis 7.2）

> 只追一条线：**XADD 怎么生成 ID → XREADGROUP 怎么推进游标/写 PEL → XACK 怎么删 → XAUTOCLAIM 怎么扫描/转交**。

### 3.1 `streamAppendItem`：ID 和顺序

`t_stream.c` 的 `streamAppendItem` 负责：

- 解析/生成 ID；
- 检查 `id > last_id`；
- 把字段编码进 listpack；
- 更新 `last_id`、`length`、`entries_added`。

简化：

```c
int streamAppendItem(stream *s, robj **argv, int64_t numfields,
                     streamID *added_id, streamID *use_id, int seq_given) {
    streamID id;
    if (use_id) {
        if (seq_given) {
            id = *use_id;
        } else {
            // 只给了 ms，seq 用 0 或 last.seq+1
        }
        if (streamCompareID(&id, &s->last_id) <= 0) {
            errno = EDOM;
            return C_ERR;
        }
    } else {
        // 自动 ID：当前 ms；如果和 last 同 ms，seq+1
    }
    // 追加到 rax/listpack
    s->last_id = id;
    s->length++;
    s->entries_added++;
    if (added_id) *added_id = id;
    return C_OK;
}
```

这解释了为什么：

- `XADD s *` 在同一毫秒内会得到 `ms-0`、`ms-1`……
- `XADD s 0-0` 被拒绝；
- 显式 ID 小于等于 last 会被拒绝。

### 3.2 `streamCreateCG` / `streamCreateConsumer` / `streamCreateNACK`

消费者组相关结构：

```c
streamCG *streamCreateCG(stream *s, char *name, size_t namelen,
                         streamID *id, long long entries_read) {
    streamCG *cg = zmalloc(sizeof(*cg));
    cg->last_id = *id;
    cg->entries_read = entries_read;
    cg->pel = raxNew();
    cg->consumers = raxNew();
    // 插入 s->cgroups
    return cg;
}
```

`streamCreateNACK` 创建 pending 记录：

```c
streamNACK *streamCreateNACK(stream *s, streamConsumer *consumer, streamID *id) {
    streamNACK *nack = zmalloc(sizeof(*nack));
    nack->delivery_time = mstime();
    nack->delivery_count = 1;
    nack->consumer = consumer;
    nack->id = *id;
    return nack;
}
```

### 3.3 `xreadCommand`：`>` 与 `0`

`xreadCommand` 同时处理 `XREAD` 和 `XREADGROUP`。核心分支：

```text
if group:
    cg = streamLookupCG(s, groupname)
    consumer = streamLookupConsumer(cg, consumername)
    if id == ">":
        // 读 cg->last_id 之后的新消息
        // 对每条消息：写 group PEL + consumer PEL（除非 NOACK）
        // 推进 cg->last_id
    else:
        // 读 consumer->pel 里的 pending 历史
        // 不推进 cg->last_id
else:
    // 普通 XREAD：按 ID 读，不写 PEL
```

关键：**只有 `>` 会推进组游标**。`0` 是「重读我的 pending」，不会把新消息分给别人。

### 3.4 `xackCommand`：同时删两层 PEL

```c
void xackCommand(client *c) {
    streamCG *group = ...;
    int acknowledged = 0;
    for (每个 ID) {
        streamNACK *nack;
        if (raxFind(group->pel, id, &nack)) {
            pelListUnlink(group, nack);
            raxRemove(group->pel, id, NULL);
            if (nack->consumer)
                raxRemove(nack->consumer->pel, id, NULL);
            streamDestroyNACK(s, nack, id);
            acknowledged++;
        }
    }
    addReplyLongLong(c, acknowledged);
}
```

`XACK` 返回真正删掉的条数；重复 ACK 返回 0。它不会删除 Stream 里的消息，只是「签字」。

### 3.5 `xpendingCommand`：PEL 的两种视图

```text
XPENDING s g
  -> [total, min-id, max-id, [[consumer, count], ...]]

XPENDING s g [IDLE min-idle] start end count [consumer]
  -> [[id, consumer, idle-ms, delivery-count], ...]
```

第一种是摘要，第二种是范围明细。`IDLE` 过滤「已经放了多久」，是判断「消费者是不是卡住」的关键。

### 3.6 `xclaimCommand`：精确认领

```c
void xclaimCommand(client *c) {
    minidle = parse(argv[4]);
    for (每个 ID) {
        nack = raxFind(group->pel, id);
        if (!nack) {
            if (force) { /* 为已存在的 Stream 项创建 NACK */ }
            else continue;
        }
        if (mstime() - nack->delivery_time < minidle) continue;
        // 从旧 consumer PEL 移除，插入新 consumer PEL
        nack->consumer = consumer;
        nack->delivery_time = mstime();
        if (!justid) nack->delivery_count++;
    }
}
```

`FORCE` 可以为「Stream 里有、但 PEL 里没有」的消息创建 pending；`JUSTID` 只返回 ID、不增加 delivery count。

### 3.7 `xautoclaimCommand`：游标扫描

`XAUTOCLAIM` 是 `XPENDING` + `XCLAIM` 的批处理版：

```text
XAUTOCLAIM s g c2 5000 0-0 COUNT 100
  -> [next-cursor, claimed, deleted]
```

关键逻辑：

- 从 `start` 开始在 `group->pel` 里扫描；
- 对每个 NACK：
  - 如果 Stream 项已经不存在（XDEL/XTRIM），从 PEL 删除，加入 `deleted`；
  - 如果 idle < min-idle，跳过；
  - 否则转给新 consumer，`delivery_time=now`，`delivery_count++`（JUSTID 除外）；
- 返回 `next-cursor`，下一次从这个 ID 继续；
- 到末尾时 next-cursor 为 `0-0`。

它把「扫描 PEL」和「改 owner」合并成一次命令，避免客户端先 `XPENDING` 再逐条 `XCLAIM` 的往返和竞态。

### 3.8 `XDEL` / `XTRIM` 与 PEL

`XDEL` 只删 Stream 里的 listpack 项，不动 `group->pel`。所以：

```text
XDEL s 1000-0
XPENDING s g          // 1000-0 还在
XAUTOCLAIM ...        // 发现流项不存在 -> 删 PEL，返回 deleted
```

`XTRIM` 同理。这个设计是「PEL 是回执，不是索引」的直接结果。

### 3.9 配置与观测

| 配置/指标 | 作用 |
|---|---|
| `stream-node-max-bytes` | 单个 listpack 节点最大字节数，影响内存/遍历 |
| `stream-node-max-entries` | 单个节点最大条目数 |
| `XINFO STREAM` | length、last-generated-id、first/last entry、groups |
| `XINFO GROUPS` | last-delivered-id、entries-read、lag、pending、consumers |
| `XINFO CONSUMERS` | seen-time、active-time、pending |
| `XPENDING` | 总 pending、最老/最新 ID、每个 consumer 的 pending |
| `XADD MAXLEN/MINID` | 控制日志长度，避免无限增长 |

### 3.10 语言对照

- **Kafka**：分区日志 + consumer offset；重平衡时分区整体换 owner，重复来自未提交 offset。Redis Streams 的 PEL 更细，但吞吐/分区能力弱。
- **RocketMQ**：消费进度 + 重试队列；PEL 类似「消费未确认」，但 RocketMQ 有 broker 端的重试主题。
- **RabbitMQ**：unacked + basic.ack；消费者断连后消息重新入队，语义和 PEL 很像，但 RabbitMQ 没有「按 ID 重读历史」。
- **C++ / Redis Streams 客户端**：redis-plus-plus 的 `StreamConsumer` 封装了 XREADGROUP/XACK/XAUTOCLAIM；Rust 的 redis-rs 也有 stream 模块。
- **NATS JetStream**：有 ack、redelivery、consumer，但基于 subject/stream，不是单 key。

Redis Streams 的独特点是：**日志、组游标、PEL 都在同一个 key 里**，所以它轻量，但受单 key 的槽/内存限制。

---

## 4. 关键设计技巧

### 技巧 1：ID 是逻辑时间，不是数组下标

- **做法**：`ms-seq`，同毫秒 seq 递增；显式 ID 必须大于 last。
- **为什么有效**：按 ID 范围读、组游标、PEL 排序都只需要比较；ID 还能表达「消息大概什么时候产生」。
- **代价**：不能插入历史；时钟回拨时自动 ID 会沿用 last.ms 递增 seq，而不是回退。
- **适用边界**：追加日志、事件流。需要「任意位置插入」的场景不适合。

### 技巧 2：组游标 + PEL 分离

- **做法**：`last_delivered_id` 负责「下一条新消息从哪开始」；PEL 负责「哪些消息已投递但未确认」。
- **为什么有效**：新消息分配和失败重投是两件事；游标只前进，PEL 可以独立清理/认领。
- **代价**：PEL 会占额外内存；游标前进不代表消费成功。
- **适用边界**：所有「至少一次 + 消费者组」系统。

### 技巧 3：XACK 同时删两层 PEL

- **做法**：全局 PEL 和 consumer PEL 共享 NACK；ACK 时两处都删。
- **为什么有效**：`XPENDING` 既能看全组，也能看单消费者；不会出现「全组已确认、单消费者还挂着」的幽灵。
- **代价**：删除路径要维护两个索引；并发认领时要小心引用。
- **适用边界**：需要按 consumer 审计 pending 的系统。

### 技巧 4：XCLAIM 精确、XAUTOCLAIM 批量

- **做法**：XCLAIM 指定 ID；XAUTOCLAIM 用 cursor + idle 扫描，顺带清理已删除的 PEL。
- **为什么有效**：精确认领适合业务补偿；批量扫描适合「消费者崩溃后自动接手」的守护进程。
- **代价**：XAUTOCLAIM 可能扫很多条目；idle 阈值设得不好会误抢正在处理的消息。
- **适用边界**：消费者可能崩溃、需要自动恢复的队列。idle 要大于正常处理时间。

### 技巧 5：XDEL 不动 PEL，XAUTOCLAIM 清僵尸

- **做法**：Stream 删除和 PEL 删除分离；XAUTOCLAIM 发现流项不存在时删 NACK。
- **为什么有效**：保留「消费者欠了哪条消息」的事实；清理交给认领路径，避免 XDEL 变成 O(PEL) 扫描。
- **代价**：PEL 可能短时间包含已删除 ID；`XPENDING` 会显示僵尸。
- **适用边界**：允许延迟清理的系统；合规删除要另外审计 PEL。

### 技巧 6：至少一次 + 业务幂等

- **做法**：不追求 broker 端 exactly-once；消息带业务唯一键，消费端去重。
- **为什么有效**：崩溃窗口无法消除；把「重复」变成业务可处理的问题，比在 broker 里做分布式事务简单。
- **代价**：需要去重表/唯一索引；去重窗口要覆盖最大重投延迟。
- **适用边界**：所有至少一次队列。真正 exactly-once 需要端到端事务/幂等，不只是 MQ 的事。

---

## 5. 反例与边界

| 看起来对的用法 | 实际问题 | 正确做法 |
|---|---|---|
| `XREADGROUP` 后不 `XACK` | PEL 无限增长，内存上涨 | 处理成功必须 ACK；监控 PEL 最老 idle |
| `XACK` 放在业务事务之外 | 业务成功但 ACK 前崩溃 -> 重复 | 业务写入 + 去重记录同事务，再 ACK |
| 用 `XDEL` 清 PEL | PEL 仍有记录，`XPENDING` 继续显示 | 用 XACK 或 XAUTOCLAIM 清理 |
| `XAUTOCLAIM` idle 设得太小 | 抢走正在处理的消息，重复执行 | idle > 正常处理 p99；配合心跳/续期 |
| 消费者组从 `0` 开始读历史 | 把所有历史都投递一遍，PEL 爆 | 新建组用 `$` 或明确回填策略 |
| 一个 group 几百个消费者 | PEL/consumer 管理成本高，分配不均 | 控制消费者数量；按业务分 group |
| Stream 不裁剪 | 内存无限增长 | MAXLEN/MINID + 监控 |
| 把 Stream 当 Kafka 分区 | 单 key 受槽限制，吞吐有限 | 多 key/多 Stream 分片；或换 Kafka |
| 认为 `XACK` 删除消息 | 只删 PEL，不删 Stream | 需要删日志用 XDEL/XTRIM |
| 用 `XREADGROUP 0` 读新消息 | `0` 读 pending 历史，不读新消息 | 新消息用 `>` |

### 压力下会发生什么

- **消费者变慢**：PEL 增长，`XINFO GROUPS` 的 pending 上升；组游标继续前进，但未确认积压。
- **消费者崩溃**：PEL 不动；`XAUTOCLAIM` 在 idle 阈值后接手；重复投递。
- **大量 pending**：`XPENDING`/`XAUTOCLAIM` 扫描成本上升；需要分批 cursor、限制 COUNT。
- **Stream 裁剪**：XTRIM 后 PEL 里可能出现已删除 ID；XAUTOCLAIM 清理。
- **阻塞读**：`XREADGROUP BLOCK` 会占住连接；消费者要用连接池/独立连接。
- **集群**：Stream key 落一个槽；多 key 操作要同槽；热点 Stream 无法靠加节点拆分。
- **主从切换**：PEL 会随 RDB/AOF 复制；但故障转移窗口内可能重复/丢 ACK，仍需幂等。

---

## 6. 最小实现（C++20）

> 目标：把「ID + 追加日志 + 组游标 + 双层 PEL + ACK + XCLAIM/XAUTOCLAIM」做成能跑、能测、能破坏的小系统。不是完整 Redis Streams，但每条不变量都有测试。

### 6.1 文件与结构

```text
day-020-streams/
├── README.md
└── code/
    ├── CMakeLists.txt
    ├── main.cpp                  # 命令行入口
    ├── demo.cpp                  # 消费/崩溃/认领故事
    ├── bench.cpp                 # XADD / XREADGROUP / XAUTOCLAIM
    ├── src/
    │   ├── common.hpp            # i64 时间别名
    │   ├── id.hpp/.cpp           # ms-seq 解析/比较/递增
    │   ├── entry.hpp             # Field + Entry
    │   ├── stream.hpp/.cpp       # 追加日志、范围读、XDEL/XTRIM
    │   ├── group.hpp/.cpp        # 组游标、PEL、ACK、claim/autoclaim
    │   └── broker.hpp/.cpp       # 命令门面（xadd/xreadgroup/...）
    └── tests/
        ├── test_support.hpp/.cpp # 断言 + 字段构造
        ├── test_registry.cpp     # 14 个用例
        ├── tests_stream.cpp      # ID/XADD/XRANGE/XTRIM
        └── tests_group.cpp       # group/PEL/ACK/claim/noack
```

职责边界：`stream.cpp` 不知道 group；`group.cpp` 只通过 `Stream&` 查 entry；`broker.cpp` 只做组合和门面。所有文件低于 600 行（最大 `group.cpp` 213 行）。

### 6.2 ID 与 XADD

```cpp
Id Stream::add(std::vector<Field> fields, std::optional<Id> explicit_id,
               std::size_t maxlen, i64 now_ms) {
    Id id;
    if (explicit_id) {
        id = *explicit_id;
        if (id == Id{0, 0}) throw ...;
        if (!entries_.empty() && !(last_id_ < id)) throw ...;
    } else {
        const auto now = static_cast<std::uint64_t>(std::max<i64>(0, now_ms));
        if (entries_.empty()) id = Id{now, now == 0 ? 1 : 0};
        else if (now > last_id_.ms) id = Id{now, 0};
        else id = Id{last_id_.ms, last_id_.seq + 1};
    }
    entries_.push_back(Entry{id, std::move(fields)});
    last_id_ = id;
    ++entries_added_;
    if (maxlen) trim_maxlen(maxlen);
    return id;
}
```

### 6.3 XREADGROUP：游标 + PEL

```cpp
std::vector<Entry> ConsumerGroup::read_new(Stream& stream, const std::string& consumer_name,
                                           std::size_t count, i64 now_ms, bool noack) {
    ConsumerState& c = consumer(consumer_name, now_ms);
    c.active_time_ms = now_ms;
    const auto entries = stream.after(last_delivered_, count);
    for (const Entry& entry : entries) {
        last_delivered_ = entry.id;
        ++entries_read_;
        if (!noack) add_pending(entry, consumer_name, now_ms);
    }
    return entries;
}
```

`read_pending` 走 `consumer.pending`，不会推进组游标。

### 6.4 XACK

```cpp
bool ConsumerGroup::remove_pending(Id id) {
    auto it = pel_.find(id);
    if (it == pel_.end()) return false;
    consumers_[it->second.consumer].pending.erase(id);
    pel_.erase(it);
    return true;
}
```

`XACK` 对每个 ID 调 `remove_pending`，返回真正删掉的条数。

### 6.5 XAUTOCLAIM

```cpp
ClaimResult ConsumerGroup::autoclaim(Stream& stream, const std::string& consumer_name,
                                     i64 min_idle_ms, Id start, std::size_t count,
                                     i64 now_ms, bool justid) {
    ClaimResult result;
    auto it = pel_.lower_bound(start);
    while (it != pel_.end() && result.claimed.size() < count) {
        const Id id = it->first;
        const auto entry = stream.find(id);
        if (!entry) {
            result.deleted.push_back(id);
            pel_.erase(it++);   // 僵尸 PEL
            continue;
        }
        if (now_ms - it->second.delivery_time_ms < min_idle_ms) {
            ++it;
            continue;
        }
        // 转 owner，delivery_count++（JUSTID 除外）
    }
    result.next = (it == pel_.end()) ? Id{0, 0} : it->first;
    return result;
}
```

### 6.6 运行

```bash
cd step1/week-03-redis/day-020-streams/code
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

其他入口：

```bash
./build/streams_demo --demo
./build/streams_demo --bench
./build/streams_demo --list
./build/streams_demo --case autoclaim
```

### 6.7 预期输出（节选）

```text
== 1. XADD ==
  1700000000000-0 / 1700000000000-1 / 1700000000000-2

== 2. XREADGROUP worker-1 ==
  读到 2 条；PEL=2；c1 pending=2

== 3. XACK a ==
  PEL=1（a 已签收，b 仍在）

== 4. worker-1 崩溃，worker-2 XAUTOCLAIM ==
  claimed=1，old owner 的 b 被接手；delivery_count=2
  PEL 现在归 worker-2=1

== 5. XDEL 之后的僵尸 PEL ==
  XDEL b 后 PEL 仍=1（XDEL 不动 PEL）
  XAUTOCLAIM 清掉 deleted=1，PEL=0
```

### 6.8 14 个用例

| 组 | 用例 | 验证的不变量 |
|---|---|---|
| ID | `id` | 解析/比较/递增；0-0 保留 |
| 日志 | `xadd_read` | 自动 ID；同 ms seq+1；显式 ID；XRANGE/XREAD |
| 日志 | `xadd_order` | 0-0 / 等于 / 小于 last 被拒绝 |
| 日志 | `trim` | MAXLEN/MINID 裁剪，first_id 前移 |
| 组 | `group_read` | `>` 读新消息，游标前进，PEL 增加 |
| 组 | `group_start_last` | `$` 创建组只读新消息 |
| 组 | `ack` | XACK 删除 PEL；重复 ACK 返回 0 |
| 组 | `pending_summary` | 总 pending、min/max、按 consumer 计数 |
| 组 | `read_pending` | `0` 读历史，delivery_count 增加 |
| 认领 | `autoclaim` | idle 过滤、cursor、owner/delivery_count |
| 认领 | `autoclaim_deleted` | XDEL 后 PEL 仍在；XAUTOCLAIM 清僵尸 |
| 认领 | `xclaim` | 精确认领；FORCE 创建 NACK；JUSTID |
| 组 | `noack` | NOACK 不写 PEL |
| 组 | `groups_info` | XINFO 风格 lag/pending/consumers；DELCONSUMER |

### 6.9 基准（本机实测）

环境：Windows 11 + MinGW-w64 g++ 15.2，Release（`-O2`），单线程。

| 实验 | 结果 |
|---|---|
| 10 万条 XADD | 18.5ms |
| XREADGROUP 10 万条 | 36.5ms；PEL=100000 |
| XAUTOCLAIM 10 万条 | 53.9ms |

（`Stream::find` 如果写成线性扫描，XAUTOCLAIM 会退化成 O(n²)，10 万条要 10 秒；改成 `lower_bound` 后降到几十毫秒。这是本课实现时踩到的一个真实性能坑。）

### 6.10 三个实现坑

1. **`XDEL` 后 PEL 还在。** 第一版在 `XDEL` 里顺手删 PEL，测试 `autoclaim_deleted` 立刻失败：PEL 是回执，不是 Stream 的索引；删日志项不能替消费者签字。
2. **`0` 和 `>` 搞混。** `XREADGROUP ... 0` 读的是 consumer 的 pending 历史，不会推进组游标；`>` 才是新消息。把 `0` 当新消息读，会导致历史被重复投递、PEL 暴涨。
3. **XAUTOCLAIM 的 `Stream::find` 是 O(n)。** 10 万条 PEL 时，每条都从头扫 Stream，复杂度 O(n²)，基准跑到 10 秒；改成按 ID 二分查找后，降到几十毫秒。

### 6.11 生产化缺口

这个实现刻意省略了：

1. **listpack/rax 存储**：用 `std::vector<Entry>`，没有节点分裂、压缩、内存统计；
2. **阻塞读**：没有 `BLOCK`、`beforeSleep` 唤醒、超时；
3. **完整命令集**：没有 `XINFO STREAM`、`XGROUP SETID`、`XADD NOMKSTREAM`、`XTRIM LIMIT`；
4. **近似裁剪**：只实现精确 MAXLEN/MINID，没有 `~` 和 `LIMIT`；
5. **XCLAIM 选项**：没有 `IDLE/TIME/RETRYCOUNT` 的全部组合；
6. **并发**：单线程模型，没有多客户端同时 claim 的竞态；
7. **持久化/复制**：没有 RDB/AOF 编码、主从传播；
8. **消费组迁移**：没有 `XGROUP CREATECONSUMER` 的传播和 `entries_read` 校准；
9. **集群**：Stream key 受槽约束，没有跨槽聚合；
10. **监控**：没有 `XINFO` 全字段、内存、PEL 年龄分布。

这些缺口不影响本课的核心不变量，但在生产环境里，每一个都可能变成事故。

---

## 7. 如何借鉴到自己的项目

### 7.1 可以复用的模式

- **单调 ID + 游标**：日志/事件流用逻辑位置而不是数组下标。
- **组游标 + 回执清单分离**：新消息分配和失败重投是两条独立路径。
- **PEL 双层索引**：全局审计 + 单消费者视图。
- **idle + 认领**：消费者崩溃后自动接手，idle 阈值要匹配业务处理时间。
- **XDEL 不动 PEL**：日志生命周期和消费确认生命周期分开。
- **至少一次 + 幂等**：不要把重复消除寄托在 broker 上。

### 7.2 接口清单

```text
[ ] 消息 ID 是否单调、可比较、可持久化？
[ ] 消费者组的游标和 PEL 是否分开存储？
[ ] XACK 是否同时清理全局 PEL 和 consumer PEL？
[ ] XDEL/XTRIM 是否保留 PEL？僵尸 PEL 谁来清？
[ ] XAUTOCLAIM 的 idle 阈值是否大于业务 p99？
[ ] 消费者崩溃后，谁负责认领？有没有最老 idle 告警？
[ ] NOACK 的使用场景是否明确（允许丢）？
[ ] 消息是否带业务唯一键？消费端是否幂等？
[ ] Stream 是否有 MAXLEN/MINID/监控，避免无限增长？
[ ] 集群下 Stream key 的槽/热点是否评估？
```

### 7.3 迁移步骤

1. **先定 ID 和顺序**：时间戳 + 序列，或单调递增整数。
2. **实现日志 + 游标**：先做 `XADD`/`XREADGROUP >`，保证新消息不重复。
3. **加 PEL + ACK**：每条投递记录 owner/time/count；ACK 删两层。
4. **加认领**：先 XCLAIM 精确认领，再做 XAUTOCLAIM 批量扫描。
5. **做故障注入**：消费者崩溃、处理超时、XDEL、PEL 积压。
6. **加幂等**：业务唯一键 + 去重表；ACK 放在业务成功之后。
7. **加监控**：pending 数量、最老 idle、delivery_count 分布、lag。

### 7.4 决策表

| 场景 | 建议 | 理由 |
|---|---|---|
| 轻量事件流、单 key 可承载 | Redis Streams | 部署简单，PEL/ACK 内建 |
| 高吞吐、分区、长期保留 | Kafka/Pulsar | Streams 单 key/内存限制 |
| 需要逐条重试/延迟队列 | Streams + XAUTOCLAIM | 但要做幂等和死信 |
| 不能接受重复 | 不要只用至少一次队列 | 需要端到端事务/幂等 |
| 消费者很多、PEL 很大 | 控制 group/consumer 数；分批 XAUTOCLAIM | 扫描/内存成本 |
| 多 key 原子操作 | 同槽 hash tag 或改模型 | Cluster 跨槽限制 |

---

## 8. 练习

**基础**

1. 给 `XPENDING` 加一个「最老 idle」统计，超过阈值就返回告警。
2. 把 `XAUTOCLAIM` 的 COUNT 改成 10，循环 cursor 直到 0-0，统计总认领数。
3. 给 `XADD` 加 `MAXLEN ~` 的近似裁剪（可以简单地按节点批量裁）。

**进阶**

1. 实现 `XREADGROUP BLOCK`：没有新消息时阻塞，`XADD` 时唤醒（用条件变量/事件队列模拟）。
2. 实现 `XCLAIM IDLE/TIME/RETRYCOUNT` 选项。
3. 给 `XINFO STREAM` 输出 first/last entry、groups、entries-added。
4. 实现消费者心跳：长时间没有 `XREADGROUP` 的 consumer 自动从 `XINFO CONSUMERS` 标记为 idle。

**挑战**

1. 设计一个「订单事件流」的消费方案：3 个消费者、处理 p99 2s、允许重复但不能丢、PEL 告警阈值。给出 idle 阈值、重试策略、幂等键和回滚方案。
2. 比较 Redis Streams PEL、Kafka consumer offset、RabbitMQ unacked：三者的「未确认」状态分别存在哪？消费者崩溃后如何恢复？
3. 写一页设计说明：如果 Stream 每秒 50 万条、保留 7 天，Redis Streams 是否合适？给出内存、槽、PEL、裁剪的量化分析。

---

## 9. 自测题

<details>
<summary>点击展开答案</summary>

1. **问题**：`XADD` 的 ID 为什么必须大于最后一条？`0-0` 为什么不能用？
   **答案**：ID 是日志位置，范围查询、组游标、PEL 排序都依赖单调性；插入更小 ID 会破坏顺序。`0-0` 是保留的最小 ID，用于表示「从头开始」等语义，不能作为消息 ID。

2. **问题**：`XREADGROUP ... >` 和 `XREADGROUP ... 0` 有什么区别？
   **答案**：`>` 读 `last_delivered_id` 之后的新消息，并推进组游标、写 PEL；`0` 读当前 consumer 的 pending 历史，不推进组游标、不分配新消息。

3. **问题**：`XACK` 删除了什么？会删除 Stream 里的消息吗？
   **答案**：XACK 从 group PEL 和 consumer PEL 删除对应的 NACK，表示「已确认」；不会删除 Stream 里的日志项。删日志用 XDEL/XTRIM。

4. **问题**：`XDEL` 后为什么 `XPENDING` 还能看到消息？什么时候会消失？
   **答案**：PEL 是回执，和 Stream 日志是两套生命周期；XDEL 只删日志项。PEL 里的僵尸记录会在 XAUTOCLAIM 扫描到「流项不存在」时删除，或在 XACK 时删除。

5. **问题**：`XCLAIM` 和 `XAUTOCLAIM` 的区别是什么？
   **答案**：XCLAIM 精确指定 ID，适合业务补偿；XAUTOCLAIM 用 cursor 扫描 PEL、按 idle 过滤、批量转交，并顺带清理已删除的 PEL，适合消费者崩溃后的自动接手。

6. **问题**：为什么 Redis Streams 是至少一次，不是恰好一次？
   **答案**：消费者可能在业务成功之后、XACK 之前崩溃；PEL 仍在，消息会被重新认领并再次执行。Broker 无法知道业务是否成功，所以只能保证至少一次；恰好一次需要业务幂等/事务。

7. **问题**：`XAUTOCLAIM` 的 idle 阈值应该怎么设？
   **答案**：大于正常处理的 p99（加上网络/GC 抖动），否则会抢走正在处理的消息；同时要小于业务能接受的最大恢复时间。配合 delivery_count、最老 idle 告警和死信策略。

8. **问题**：Stream 的 PEL 很大时会有什么问题？
   **答案**：内存增长；XPENDING/XAUTOCLAIM 扫描成本上升；消费者恢复慢；需要分批 cursor、限制 COUNT、及时 ACK、清理僵尸、监控最老 idle。

</details>

---

## 10. 模式卡片

```text
模式名称：追加日志 + 组游标 + PEL
解决什么问题：多消费者分工消费，消费者崩溃后消息不能丢，还要能重读历史。
核心机制：单调 ID；组 last_delivered_id 分配新消息；PEL 记录已投递未确认；
          XACK 删 PEL；XCLAIM/XAUTOCLAIM 转交 pending。
代价/限制：PEL 占内存；至少一次会重复；XDEL 不删 PEL，可能留下僵尸；
          单 key 受槽/内存限制。
不适用场景：要求 exactly-once 且业务不能幂等；超高吞吐/长期保留；
          需要跨 key 原子消费。
一个最小例子：XREADGROUP 读 1000-0 -> PEL；崩溃；XAUTOCLAIM idle 5s
          转给 c2；c2 处理并 XACK。
```

```text
模式名称：idle + 游标认领（XAUTOCLAIM）
解决什么问题：消费者崩溃/卡住后，pending 消息要自动转给健康消费者，不能人工逐条处理。
核心机制：从 cursor 扫描 PEL；idle >= 阈值才转交；更新 owner/delivery_time/count；
          返回 next-cursor 和 deleted IDs；到末尾 cursor=0-0。
代价/限制：idle 太小会误抢；扫描大 PEL 有成本；转交后仍可能重复。
不适用场景：处理时间不可预测且没有心跳/续期；PEL 极大且不能分批。
一个最小例子：XAUTOCLAIM s g c2 5000 0-0 COUNT 100 -> next-cursor + 100 条。
```

---

## 11. 下次预习

- **Day 21 · 周复盘：缓存架构的五个坑**。
- 带着三个问题读：
  1. 缓存穿透、击穿、雪崩分别对应什么失败模式？
  2. `singleflight` / 逻辑过期 / 降级分别解决哪一层问题？
  3. 热 key 和大 key 在 Cluster 下会怎样放大？
- 回看本周 Day 15–20：rehash、过期淘汰、持久化、复制、Cluster、Streams，最后都要落到「边界 + 失败模式 + 观测」上。

---

## 参考资料

- Redis 官方文档：[Redis Streams](https://redis.io/docs/latest/develop/data-types/streams/)、[XADD](https://redis.io/commands/xadd/)、[XREADGROUP](https://redis.io/commands/xreadgroup/)、[XACK](https://redis.io/commands/xack/)、[XPENDING](https://redis.io/commands/xpending/)、[XCLAIM](https://redis.io/commands/xclaim/)、[XAUTOCLAIM](https://redis.io/commands/xautoclaim/)（访问日期 2026-11-28）。
- Redis 源码 7.2：`src/t_stream.c`、`src/stream.h`（访问日期 2026-11-28）。
- Redis 源码：[t_stream.c](https://github.com/redis/redis/blob/7.2/src/t_stream.c)、[stream.h](https://github.com/redis/redis/blob/7.2/src/stream.h)。
- `redis.conf` 注释：`stream-node-max-bytes`、`stream-node-max-entries`。
- 本仓库：[Day 19 Redis Cluster](../day-019-cluster/README.md)、[Day 18 主从复制](../day-018-replication/README.md)、[Day 16 过期删除与淘汰](../day-016-expire-evict/README.md)。
- 本课代码：[src/](code/src/)、[tests/](code/tests/)、[main.cpp](code/main.cpp)、[CMakeLists.txt](code/CMakeLists.txt)。
