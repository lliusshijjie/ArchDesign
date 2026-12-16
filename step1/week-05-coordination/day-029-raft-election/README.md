---
day: "29"
title: "Raft 选举与日志复制"
tool: "etcd raft"
source:
  - "raft/raft.go：raft 结构、RequestVote、AppendEntries、startElection、becomeLeader"
  - "raft/raft.go：handleRequestVote、handleAppendEntries、maybeCommit、bcastAppend"
  - "raft/log.go：raftLog、lastIndex、term、maybeAppend"
  - "raft/tracker/progress.go：nextIndex、matchIndex、inflights"
  - "Raft 论文：Leader Election、Log Replication、Safety"
  - "本课 code/src/raft_node.cpp、cluster.cpp"
patterns:
  - "term 与多数派"
  - "RequestVote / AppendEntries"
  - "日志匹配（log matching）"
  - "commit index 与多数派复制"
  - "term fencing"
  - "分区下多数派继续、少数派不能提交"
prerequisites:
  - "W5 primer"
  - "Day 28 Mini Broker：append-only 日志、offset、ack"
  - "多数派、超时、异步网络的基本概念"
estimated_minutes: 120
primary_language: "C++20"
secondary_language: "Rust"
---

# Day 29 · Raft 选举与日志复制

> **一句话结论**：Raft 用**单调 term** 把“第几届领导”分开，用**多数派**选出唯一 leader，用 **AppendEntries 的 prevLogIndex/prevLogTerm** 保证日志匹配，再把「多数派已复制 + 当前 term」的日志推进 commit index。旧 term 的 leader 会被拒绝；少数派能选举但不能提交。

---

## 0. 本次问题

3 个节点要选一个 leader 处理支付日志：

- 为什么 3 个节点能容忍 1 个挂，但不能容忍 2 个？
- 两个节点同时拉票，谁能赢？split vote 怎么办？
- 旧 leader 还活着，它的写会不会覆盖新 leader 的日志？
- 日志复制到 1 个 follower 能不能提交？为什么要等多数派？
- follower 日志落后/冲突，怎么追上/覆盖？

五个问题对应五组机制：

1. **term**：每届选举一个 term；旧 term 的请求被拒绝；
2. **RequestVote**：候选人的日志至少和投票者一样新，才能拿到票；
3. **AppendEntries**：prevLogIndex/prevLogTerm + 冲突截断，保证日志匹配；
4. **commit index**：多数派已复制且属于当前 term 的日志才能提交；
5. **分区/追赶**：少数派不能提交；多数派选新 leader；旧 follower 通过回退 nextIndex 追赶。

---

## 0.5 先建立直觉

### 一句话直觉

> **Raft 像选班长 + 抄作业本。**
>
> 每届班长（term）先拉票（RequestVote），拿到过半数就当班长；班长把每条规定按页抄给同学（AppendEntries），并检查“上一页是不是同一个版本”（prevLogTerm）——对不上就退回去让班长补。只有过半数同学抄到、且是本届班长的规定，才算正式通过（commit）。掉线的同学回来，班长从后往前找到他能接上的页，再补齐。

### 生活类比

| Raft 里的东西 | 生活里的东西 | 为什么像 |
|---|---|---|
| term | 第几届班长 | 旧届的班长证作废 |
| follower/candidate/leader | 同学/候选人/班长 | 角色状态 |
| RequestVote | 拉票 | 候选人请求支持 |
| quorum | 过半数 | 多数派决策 |
| AppendEntries | 抄作业本 | 班长复制日志 |
| prevLogIndex/prevLogTerm | 上一页页码/版本 | 检查日志是否对得上 |
| commit index | 已正式通过的页数 | 可以应用状态机 |
| log matching | 同一位置同一 term 之前必然一致 | 日志不变量 |
| term fencing | 旧班长证无效 | 拒绝旧 leader |
| partition | 班级分成两拨 | 少数派不能做决定 |

### 只需要记住三个词

1. **term**：选举的“届数”，单调递增；请求带 term，旧 term 被拒绝。
2. **多数派**：3 节点要 2 票/2 副本；只有多数派能选 leader 和提交。
3. **日志匹配**：同一 index+term 的日志之前必然相同；冲突时截断 follower 的后续日志。

### 第一遍可以先跳过

- 选举超时的随机化/provider、PreVote；
- etcd 的 `Progress` inflights 优化、批处理；
- 日志压缩/快照、成员变更；
- 本文第 6 节的 C++ 代码和基准。

第一遍只读：**0.5、1、2、4、5**，能画出 RequestVote/AppendEntries 和 commit 的图，并回答“为什么少数派不能提交”，就够了。

---

## 1. 设计背景：约束从哪里来

### 1.1 异步网络 + 没有准确时钟

节点可能：

- 崩溃/重启；
- 网络延迟/丢包/分区；
- 时钟漂移；
- GC 停顿。

所以不能用“固定 leader + 心跳绝对可靠”；必须用超时怀疑 + 多数派选举 + term fencing。

### 1.2 为什么是 term

term 是逻辑时钟：

- 每次选举 `term++`；
- 请求带 term，收到更大 term 的请求要降级 follower；
- 旧 term 的 leader 请求会被 follower 拒绝。

没有 term：

- 旧 leader 恢复后可能继续收买 follower；
- 两个 leader 同时存在，日志可能分叉。

### 1.3 为什么是多数派

3 个节点：

- 任意两个多数派必然有交集；
- 一个 term 最多一个 leader（两个多数派不能同时拿到超过一半的票）；
- 已提交的日志在至少一个多数派里，新 leader 必须包含它。

2 个节点：容忍 0 个故障（因为 1 个副本不能和旧 leader 区分）；3 个节点容忍 1 个；5 个容忍 2 个。

### 1.4 为什么日志要“匹配”

如果 leader 只发“追加”，follower 可能：

- 有未提交的旧 term 日志；
- 有冲突日志；
- 缺页。

`prevLogIndex/prevLogTerm` 让 follower 检查“我上一页是不是和 leader 一致”：

- 一致 -> append；
- 不一致 -> 拒绝，leader 回退 `nextIndex` 再试；
- 冲突 -> 截断 follower 冲突后缀，再 append leader 的。

### 1.5 为什么 commit 要当前 term

Raft 论文的 commit 规则：

> leader 只能提交包含当前 term 日志的 entry（通过计数副本），不能只因为“旧 term 日志在多数派”就提交。

否则可能提交一个后来会被覆盖的旧 term entry。实际实现常用“当前 term 的 entry 提交后，之前 term 的 entry 也一起提交”。

### 1.6 关键约束

| 约束 | 具体表现 | 对设计的影响 |
|---|---|---|
| 网络异步 | 丢包/分区/延迟 | 超时、重试、多数派 |
| 节点故障 | 崩溃/重启 | 选举、追赶 |
| 旧 leader | 仍可能发请求 | term fencing、拒绝旧 term |
| 日志冲突 | follower 有不同日志 | prevLog 检查、截断 |
| 提交 | 多数派复制 | commit index/current term |
| 性能 | 每次写要 RPC | 批量/流水线（Day30+） |

### 1.7 三个失败模式

**失败模式 1：没有 term。**

旧 leader 恢复后继续发 AppendEntries，follower 接受，日志分叉。

**失败模式 2：接受日志较旧的候选人。**

新 leader 缺少已提交日志，提交记录丢失。

**失败模式 3：只复制到 1 个 follower 就提交。**

leader 挂了，该 follower 也可能挂；新 leader 没有该日志，已提交数据丢失。

---

## 2. 架构与数据流

### 2.1 角色

```mermaid
stateDiagram-v2
    [*] --> Follower
    Follower --> Candidate: election timeout
    Candidate --> Candidate: split vote / timeout
    Candidate --> Leader: majority votes
    Candidate --> Follower: higher term / AppendEntries
    Leader --> Follower: higher term
```

### 2.2 选举

```mermaid
sequenceDiagram
    participant N0 as node0
    participant N1 as node1
    participant N2 as node2
    N0->>N1: RequestVote(term=1, lastLog)
    N0->>N2: RequestVote(term=1, lastLog)
    N1-->>N0: granted
    N2-->>N0: granted
    Note over N0: votes=3 >= quorum 2 -> Leader
    N0->>N1: AppendEntries(heartbeat)
    N0->>N2: AppendEntries(heartbeat)
```

### 2.3 日志复制

```mermaid
sequenceDiagram
    participant L as Leader
    participant F as Follower
    L->>F: AppendEntries(prev=1,term=1, entries=[2,3])
    alt prev 匹配
        F->>F: append / truncate conflict
        F-->>L: success, match=3
        L->>L: majority match -> commit=3
    else prev 不匹配
        F-->>L: fail, conflict
        L->>L: nextIndex--
    end
```

### 2.4 关键对象

| 对象 | 职责 | 生命周期 |
|---|---|---|
| `RaftNode` | term/role/log/commit/next/match | 节点 |
| `LogEntry` | index/term/command | 日志 |
| `RequestVote` | 候选人拉票 | 一次选举 |
| `AppendEntries` | 日志/心跳 | 一次 RPC |
| `VoteResponse` | 投票结果/term | 一次 RPC |
| `AppendEntriesResponse` | 成功/冲突/term | 一次 RPC |
| `RaftCluster` | 确定性网络/分区/tick | 测试 |

### 2.5 五条不变量

1. **一个 term 最多一个 leader。**
2. **选举安全**：拿到多数票的候选人，日志至少和多数派一样新。
3. **日志匹配**：同 index/term 的 entry，之前所有 entry 相同。
4. **leader 完整性**：已提交 entry 必然出现在未来 leader 的日志里。
5. **提交规则**：只有多数派复制且当前 term 的 entry 能推进 commit。

---

## 3. 源码关键路径（etcd raft）

### 3.1 `raft` 结构

etcd `raft.go`：

```go
type raft struct {
    Term  uint64
    Vote  uint64
    state StateType // Follower/Candidate/Leader
    lead  uint64
    raftLog *raftLog
    prs tracker.ProgressTracker
    msgs []raftpb.Message
    ...
}
```

- `Term`：当前 term；
- `Vote`：本 term 投给谁；
- `raftLog`：日志；
- `prs`：每个 peer 的 next/match；
- `msgs`：待发送消息。

### 3.2 `stepFollower` / `startElection`

`startElection`：

1. 清空选票；
2. `Term++`；
3. 投自己；
4. 状态 Candidate；
5. 向所有 peer 发 RequestVote。

`handleRequestVote`：

- term 小于当前 -> 拒绝；
- term 大于当前 -> 降级 follower，更新 term；
- 已投票给别人 -> 拒绝；
- 候选人日志不够新 -> 拒绝；
- 否则投票。

### 3.3 `handleAppendEntries`

etcd：

```text
if m.Term < r.Term: reject
if m.Term > r.Term: become follower
if prevLogIndex > lastIndex: reject (conflict)
if term(prevLogIndex) != prevLogTerm: reject
maybeAppend(prevLogIndex, prevLogTerm, leaderCommit, entries)
```

`maybeAppend` 会：

- 检查日志匹配；
- 截断冲突后缀；
- 追加入口；
- 更新 commit。

### 3.4 `maybeCommit`

leader 统计每个 peer 的 `matchIndex`：

- 对每个 N，统计 `matchIndex >= N` 的节点数；
- 达到 quorum，且 `term(N) == currentTerm`；
- 更新 commit index。

### 3.5 `bcastAppend`

leader 每轮向 peers 发 AppendEntries；包含心跳/日志。

### 3.6 `Progress`（next/match/inflights）

每个 peer：

- `Next`：下一条要发的 index；
- `Match`：已确认复制的最大 index；
- `Inflights`：在途请求窗口（etcd 优化）。

失败时回退 Next；成功时推进 Match。Day30 会讲 read/index/快照等。

---

## 4. 关键设计技巧

### 技巧 1：term 做 fencing

- **做法**：每个 RPC 带 term；高 term 降级；低 term 拒绝。
- **为什么有效**：旧 leader 的请求无法被接受；选举届数单调。
- **代价**：term 增长/日志；需要持久化 term/vote。
- **适用边界**：所有 Raft-like 协议。

### 技巧 2：日志新旧比较

- **做法**：先比 lastLogTerm，再比 lastLogIndex。
- **为什么有效**：只有日志至少一样新的候选人才可能包含已提交 entry。
- **代价**：日志比较简单，但需要维护 last term/index。
- **适用边界**：Raft 选举。

### 技巧 3：prevLogIndex/prevLogTerm

- **做法**：每次 AppendEntries 带前一条的索引和 term。
- **为什么有效**：检查日志匹配；冲突时截断 follower 后缀。
- **代价**：需要回退 nextIndex，可能多次 RPC。
- **适用边界**：日志复制。

### 技巧 4：commit 当前 term

- **做法**：只提交当前 term 的 entry；旧 term 随当前 entry 一起提交。
- **为什么有效**：避免提交可能被覆盖的旧 term 日志。
- **代价**：活跃 leader 才能推进旧日志；新 leader 需要先提交一条当前 term entry。
- **适用边界**：Raft commit 规则。

### 技巧 5：多数派推进

- **做法**：只有多数派 match 才 commit。
- **为什么有效**：已提交日志在至少一个多数派中，新 leader 必须包含。
- **代价**：每次写要等多数派 RPC，延迟/吞吐受限。
- **适用边界**：强一致复制。

### 技巧 6：确定性的网络/分区模拟

- **做法**：tick 驱动、disconnect 集合、无真实线程。
- **为什么有效**：测试可重复、可注入分区/丢包/超时。
- **代价**：不是真实网络/时序；只验证协议不变量。
- **适用边界**：协议教学/单测；性能/网络用真实实现。

---

## 5. 反例与边界

| 看起来对的用法 | 实际问题 | 正确做法 |
|---|---|---|
| 不比较 term | 旧 leader 写导致分叉 | 每次 RPC 带 term，低 term 拒绝 |
| 候选人日志旧也投票 | 已提交日志可能丢 | lastLogTerm/Index 比较 |
| 只复制 1 个就提交 | leader/follower 可能同时挂 | 多数派 commit |
| 旧 term entry 直接提交 | 可能被覆盖 | 当前 term 规则 |
| 冲突不截断 | 日志分叉 | prevLog 检查 + 截断 |
| 分区少数派继续提交 | 脑裂/数据分叉 | 少数派没有 quorum，不能 commit |
| 忽略 election timeout 随机化 | 反复 split vote | 随机化 timeout |
| 认为 Raft 只选主 | 还要日志复制/提交/快照/成员变更 | 完整协议 |

### 压力下会发生什么

- **网络抖动**：选举超时频繁，term 增长；需要随机 timeout/PreVote。
- **分区**：多数派侧继续；少数派 leader 收不到多数回应，无法提交。
- **leader 崩溃**：新 leader 选举；旧 term 请求被拒；日志追赶。
- **日志冲突**：follower 有未提交旧日志；leader 回退 nextIndex，截断。
- **节点慢/GC**：心跳超时被误判；term/leader 切换，性能下降。
- **批量/流水线**：吞吐提升，但 next/match/inflight 更复杂。

---

## 6. 最小实现（C++20）

> 目标：把「term + RequestVote + AppendEntries + prevLog 检查 + 冲突截断 + 多数派 commit + 分区」做成能跑、能测、能破坏的小系统。不是 etcd，但每条 Raft 不变量都有测试。

### 6.1 文件与结构

```text
day-029-raft-election/
├── README.md
└── code/
    ├── CMakeLists.txt
    ├── main.cpp                    # 命令行入口
    ├── demo.cpp                    # 选举/复制/分区/追赶演示
    ├── bench.cpp                   # 1 万条命令复制基准
    ├── src/
    │   ├── common.hpp              # NodeId/Term/LogEntry/RPC
    │   ├── raft_node.hpp/.cpp      # 单节点状态机
    │   └── cluster.hpp/.cpp        # 确定性网络/分区/tick
    └── tests/
        ├── test_support.hpp/.cpp
        ├── test_registry.cpp       # 14 个用例
        └── tests_raft.cpp          # 选举/复制/冲突/分区
```

职责边界：`RaftNode` 只处理 RPC 和状态；`RaftCluster` 只负责投递/分区/超时驱动。所有文件低于 600 行（最大 `raft_node.cpp` 216 行）。

### 6.2 选举

```cpp
bool RaftNode::start_election() {
    role_ = Role::Candidate;
    ++current_term_;
    voted_for_ = id_;
    votes_.clear();
    votes_.insert(id_);
    election_elapsed_ = 0;
    if (votes_.size() >= quorum()) become_leader();  // 单节点立即当选
    return true;
}
```

### 6.3 RequestVote

```cpp
VoteResponse RaftNode::handle_request_vote(const RequestVote& request) {
    if (request.term < current_term_) return {current_term_, false};
    if (request.term > current_term_) become_follower(request.term);
    const bool already_voted = voted_for_ && *voted_for_ != request.candidate_id;
    const bool up_to_date = is_log_up_to_date(request.last_log_term, request.last_log_index);
    if (!already_voted && up_to_date) {
        voted_for_ = request.candidate_id;
        election_elapsed_ = 0;
        return {current_term_, true};
    }
    return {current_term_, false};
}
```

### 6.4 AppendEntries

```cpp
AppendEntriesResponse RaftNode::handle_append_entries(const AppendEntries& request) {
    if (request.term < current_term_) return {current_term_, false, 0, 0};
    if (request.term > current_term_) become_follower(request.term);
    role_ = Role::Follower;
    leader_id_ = request.leader_id;
    election_elapsed_ = 0;

    if (request.prev_log_index > last_log_index()) return fail(...);
    if (term_at(request.prev_log_index) != request.prev_log_term) return fail(...);

    for (const LogEntry& entry : request.entries) {
        if (entry.index <= last_log_index()) {
            if (term_at(entry.index) != entry.term) log_.resize(entry.index);
            else continue;
        }
        if (entry.index == log_.size()) log_.push_back(entry);
    }
    commit_index_ = std::min(request.leader_commit, last_log_index());
    return success;
}
```

### 6.5 多数派 commit

```cpp
void RaftNode::update_commit_index() {
    for (LogIndex n = last_log_index(); n > commit_index_; --n) {
        if (term_at(n) != current_term_) continue;
        int count = 1;
        for (peer) if (match_index(peer) >= n) ++count;
        if (count >= quorum()) { commit_index_ = n; break; }
    }
}
```

### 6.6 运行

```bash
cd step1/week-05-coordination/day-029-raft-election/code
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

其他入口：

```bash
./build/raft_demo --demo
./build/raft_demo --bench
./build/raft_demo --list
./build/raft_demo --case partition_majority
```

### 6.7 预期输出（节选）

```text
== 1. 选举 ==
  leader=0，term=1，leader_count=1

== 2. 日志复制/提交 ==
  node0 last=2 commit=2
  node1 last=2 commit=2
  node2 last=2 commit=2

== 3. 隔离 leader，多数派选新 leader ==
  new leader=1，term=2（旧 leader 无法提交）

== 4. 重新连通，旧 leader 追赶 ==
  node0 last=3 commit=3
```

### 6.8 14 个用例

| 组 | 用例 | 验证的不变量 |
|---|---|---|
| 初始 | `initial_follower` | 全部 follower、term 0 |
| 选举 | `single_node_leader` | 单节点选举 |
| 选举 | `majority_election` | 3 节点多数派选 leader |
| term | `vote_rejects_stale` | 旧 term 投票被拒 |
| 日志 | `log_up_to_date` | 日志旧的候选人被拒 |
| 心跳 | `heartbeat` | follower 知道 leader、重置 timer |
| 复制 | `replicate` | 三节点日志一致 |
| 提交 | `commit` | leader/follower commit 传播 |
| 冲突 | `log_conflict` | 冲突后缀被截断 |
| fencing | `term_fencing` | 旧 leader AppendEntries 被拒 |
| 分区 | `partition_minority` | 少数派不能提交 |
| 分区 | `partition_majority` | 多数派选新 leader/提交 |
| 追赶 | `catch_up` | 落后节点重连后补齐 |
| 端到端 | `end_to_end` | 3 条命令全部复制/提交 |

### 6.9 基准（本机实测）

环境：Windows 11 + MinGW-w64 g++ 15.2，Release（`-O2`），单线程。

| 实验 | 结果 |
|---|---|
| 1 万条命令 / 3 节点 | 2.3ms；leader commit=10000 |
| follower 状态 | last=10000，commit=9999（下一 tick 学到最后 commit） |

数字只说明单线程模型量级；真实 etcd 有网络、磁盘、批处理和流水线。

### 6.10 三个实现坑

1. **单节点选举没有立即成为 leader。** startElection 后只投自己，但没人回票；单节点 quorum=1，应在投票后立即检查。修复后 `single_node_leader` 通过。
2. **`become_follower` 不处理同 term 的 AppendEntries。** 候选人在同 term 收到 leader 的 AppendEntries 应降级 follower，否则可能继续当候选；实现中显式 `role_=Follower`。
3. **冲突日志不截断。** 只追加会让 follower 保留旧 term 的后缀，后续日志分叉；`term_at(index)!=term` 时 `resize(index)` 截断。

### 6.11 生产化缺口

这个实现刻意省略了：

1. **真实网络/线程/定时器**：tick 驱动、无延迟/丢包模型；
2. **持久化**：term/vote/log 不落盘；重启状态丢失；
3. **随机 election timeout/PreVote**：固定超时可能 split vote；
4. **批处理/流水线/inflight**：逐条 RPC；
5. **ReadIndex/lease read/线性一致读**：Day30；
6. **快照/日志压缩**：Day30；
7. **成员变更/joint consensus**：Day30；
8. **客户端会话/重试/幂等**：Day34；
9. **监控**：term、选举次数、commit lag、复制延迟；
10. **安全**：认证/授权/审计。

这些缺口不影响本课的核心不变量，但在生产环境里，每一个都可能变成事故。

---

## 7. 如何借鉴到自己的项目

### 7.1 可以复用的模式

- **term/epoch fencing**：旧 leader/旧请求拒绝。
- **多数派选举**：leader 需要 quorum。
- **日志匹配/冲突截断**：prevLogIndex/prevLogTerm。
- **多数派 commit**：当前 term 规则。
- **分区下多数派继续、少数派失败**。
- **确定性 tick/分区模拟**：协议测试。

### 7.2 接口清单

```text
[ ] 每个 RPC 是否带 term？低 term 是否拒绝？
[ ] 候选人的日志是否至少和投票者一样新？
[ ] AppendEntries 是否检查 prevLogIndex/prevLogTerm？
[ ] 冲突日志是否截断？
[ ] commit 是否等于多数派 match？
[ ] 是否只提交当前 term 的 entry？
[ ] 少数派是否能提交？（应该不能）
[ ] 分区恢复后 follower 是否能追赶？
[ ] term/vote/log 是否持久化？
[ ] 是否有随机 timeout/PreVote/快照/成员变更？
```

### 7.3 迁移步骤

1. **先做 term + 选举**：单节点/3 节点。
2. **加日志复制/prevLog 检查**。
3. **加 commit 多数派/current term**。
4. **加分区/追赶测试**。
5. **加持久化/随机超时/PreVote**。
6. **加 ReadIndex/快照/成员变更**（Day30）。
7. **加客户端会话/幂等/监控**。

### 7.4 决策表

| 场景 | 建议 | 理由 |
|---|---|---|
| 元数据/配置一致 | Raft/etcd/ZooKeeper | 多数派/日志 |
| 单机高可用 | 单节点/主备 | 不需要共识 |
| 跨机房 | 多数派 + 机架感知 | 延迟/可用性取舍 |
| 读多写少 | ReadIndex/lease read | Day30 |
| 日志无限增长 | 快照/压缩 | Day30 |
| 成员变更 | joint consensus | Day30 |

---

## 8. 练习

**基础**

1. 把 timeout 改成相同值，观察 split vote；再改成随机值。
2. 隔离 follower，观察心跳/日志复制。
3. 让 follower 有冲突日志，观察截断。

**进阶**

1. 实现 PreVote：候选人先试探，再真正 term++。
2. 实现 nextIndex 快速回退（conflict term/index）。
3. 实现批量 AppendEntries/流水线。
4. 实现持久化 term/vote/log。

**挑战**

1. 设计一个 5 节点跨 3 机房的 Raft 部署：quorum、选举超时、读一致性、监控。
2. 比较 Raft 和 Paxos/ZAB 的选举/日志复制/commit。
3. 写一页设计说明：网络分区时旧 leader 还能服务客户端，你会加什么 fencing/lease？

---

## 9. 自测题

<details>
<summary>点击展开答案</summary>

1. **问题**：为什么 3 节点能容忍 1 个故障？
   **答案**：多数派是 2；任意 2 个节点有交集，能选出 leader/提交。2 个节点故障只剩 1 个，没有 quorum，不能提交。

2. **问题**：term 的作用？
   **答案**：逻辑时钟/届数；每届选举 term++；请求带 term，高 term 降级，低 term 拒绝；旧 term 的 leader 不能覆盖新状态。

3. **问题**：候选人为什么要比较 lastLogTerm/Index？
   **答案**：拿到多数票的候选人必须包含所有已提交日志；日志至少和投票者一样新，否则拒绝投票，保证 leader 完整性。

4. **问题**：prevLogIndex/prevLogTerm 检查什么？
   **答案**：检查 follower 在 prevLogIndex 处的 term 是否与 leader 一致；不一致则拒绝，leader 回退 nextIndex；一致则 follower 追加日志，冲突后缀会被截断。

5. **问题**：为什么 commit 要等多数派？
   **答案**：已提交日志必须在至少一个多数派中，新 leader 才会包含它；只复制到 1 个节点，leader 和该节点同时挂会丢。

6. **问题**：为什么不能只提交旧 term 的 entry？
   **答案**：旧 term entry 可能在新 leader 上被覆盖；必须等当前 term entry 提交，间接确认之前日志。

7. **问题**：网络分区时少数派 leader 会怎样？
   **答案**：它能保持 leader 角色/接收客户端，但收不到多数派 AppendEntries 响应，commit 不推进；旧 term 请求会被多数派拒绝。

8. **问题**：Raft 和 Mini Broker 的日志有什么相同/不同？
   **答案**：相同：append-only、index/offset、日志匹配；不同：Raft 有 term/选举/多数派复制/commit，Mini Broker 只是单机存储/消费。

</details>

---

## 10. 模式卡片

```text
模式名称：term + 多数派选举
解决什么问题：异步网络/节点故障下选唯一 leader，旧 leader 不能破坏新状态。
核心机制：term 单调递增；RequestVote 比较日志新旧；多数派票数；旧 term 请求拒绝。
代价/限制：选举超时/term 增长；多数派写延迟；需要持久化 term/vote。
不适用场景：单节点/不需要共识。
一个最小例子：3 节点 term1 选 node0；旧 term0 leader 的 AppendEntries 被拒。
```

```text
模式名称：日志匹配 + 多数派 commit
解决什么问题：保证已提交日志不丢/不被覆盖。
核心机制：AppendEntries 带 prevLogIndex/prevLogTerm；冲突截断；多数派 match
          且当前 term 才 commit。
代价/限制：每次写多数派 RPC；冲突回退；需要快照/压缩。
不适用场景：允许丢数据的日志；对一致性要求低。
一个最小例子：leader 复制 a,b 到 node1/node2 -> commit2；隔离 leader 后多数派选新 leader。
```

---

## 11. 下次预习

- **Day 30 · Raft 读、快照与成员变更**。
- 带着三个问题读：
  1. ReadIndex/lease read 如何避免每条读都走日志？
  2. InstallSnapshot 怎么把快照发给落后 follower？
  3. joint consensus 如何安全地从 3 节点变到 5 节点？
- 回看本文的 2.3 和 3.6：ReadIndex/快照/成员变更都是在这套 term/日志匹配/commit 上扩展。

---

## 参考资料

- Raft 论文：[In Search of an Understandable Consensus Algorithm](https://raft.github.io/raft.pdf)（访问日期 2026-12-16）。
- etcd Raft 源码：`raft/raft.go`、`raft/log.go`、`raft/tracker/progress.go`（访问日期 2026-12-16）。
- etcd Raft：[raft.go](https://github.com/etcd-io/raft/blob/main/raft.go)、[log.go](https://github.com/etcd-io/raft/blob/main/log.go)。
- 本仓库：[W5 primer](../00-primer.md)、[Day 28 Mini Broker](../../week-04-messaging/day-028-mini-broker/README.md)。
- 本课代码：[src/](code/src/)、[tests/](code/tests/)、[main.cpp](code/main.cpp)、[CMakeLists.txt](code/CMakeLists.txt)。
