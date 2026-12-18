#include "reliable_pipeline.hpp"

#include <algorithm>
#include <stdexcept>

namespace {

std::vector<std::string_view> splitWords(std::string_view s)
{
    std::vector<std::string_view> out;
    if (s.empty()) {
        return out;
    }
    size_t pos = 0;
    while (true) {
        const size_t dot = s.find('.', pos);
        if (dot == std::string_view::npos) {
            out.push_back(s.substr(pos));
            break;
        }
        out.push_back(s.substr(pos, dot - pos));
        pos = dot + 1;
    }
    return out;
}

}  // namespace

const char* publishStatusName(PublishStatus st)
{
    switch (st) {
    case PublishStatus::kConfirmed:
        return "CONFIRMED";
    case PublishStatus::kReturnedUnroutable:
        return "RETURNED_UNROUTABLE";
    case PublishStatus::kDroppedUnroutable:
        return "DROPPED_UNROUTABLE";
    case PublishStatus::kInDoubtDisconnected:
        return "IN_DOUBT_DISCONNECTED";
    case PublishStatus::kRejectedNoQuorum:
        return "REJECTED_NO_QUORUM";
    }
    return "UNKNOWN";
}

bool IdempotentAccountStore::applyCredit(const std::string& msg_id,
                                         const std::string& account,
                                         int64_t amount)
{
    if (!seen_ids_.insert(msg_id).second) {
        ++dedup_skips_;
        return false;
    }
    balances_[account] += amount;
    ++applied_count_;
    return true;
}

int64_t IdempotentAccountStore::balance(const std::string& account) const
{
    auto it = balances_.find(account);
    return (it == balances_.end()) ? 0 : it->second;
}

ReliablePipeline::ReliablePipeline(int delivery_limit) : delivery_limit_(delivery_limit)
{
    replicas_.resize(3);
    for (int i = 0; i < 3; ++i) {
        replicas_[static_cast<size_t>(i)].id = i;
        replicas_[static_cast<size_t>(i)].alive = true;
        replicas_[static_cast<size_t>(i)].term = 1;
    }
    leader_id_ = 0;
}

void ReliablePipeline::addTopicBinding(std::string pattern)
{
    topic_bindings_.push_back(std::move(pattern));
}

void ReliablePipeline::registerConsumer(const std::string& consumer_id, size_t prefetch_count)
{
    consumers_.push_back(ConsumerSlot{consumer_id, prefetch_count, 1, {}, 0, 0, 0});
}

bool ReliablePipeline::matchTopic(std::string_view pattern, std::string_view key) const
{
    const auto p = splitWords(pattern);
    const auto k = splitWords(key);
    constexpr size_t kNpos = static_cast<size_t>(-1);
    size_t pi = 0;
    size_t ki = 0;
    size_t hash_pi = kNpos;
    size_t hash_ki = 0;
    while (ki < k.size()) {
        if (pi < p.size() && (p[pi] == "*" || p[pi] == k[ki])) {
            ++pi;
            ++ki;
        } else if (pi < p.size() && p[pi] == "#") {
            hash_pi = pi++;
            hash_ki = ki;
        } else if (hash_pi != kNpos) {
            pi = hash_pi + 1;
            ki = ++hash_ki;
        } else {
            return false;
        }
    }
    while (pi < p.size() && p[pi] == "#") {
        ++pi;
    }
    return pi == p.size();
}

void ReliablePipeline::applyCommitted(Replica& r)
{
    while (r.last_applied < r.commit_index && r.last_applied < r.log.size()) {
        const RaftEntry& e = r.log[static_cast<size_t>(r.last_applied)];
        if (e.op == LogOp::kEnqueue) {
            r.ready.push_back(e.msg);
        } else {
            for (auto it = r.ready.begin(); it != r.ready.end(); ++it) {
                if (it->broker_seq == e.msg.broker_seq) {
                    r.ready.erase(it);
                    break;
                }
            }
            r.settled_seqs.insert(e.msg.broker_seq);
        }
        ++r.last_applied;
    }
}

void ReliablePipeline::syncReplica(Replica& follower, const Replica& leader)
{
    if (follower.log.size() > follower.commit_index) {
        follower.log.resize(static_cast<size_t>(follower.commit_index));
    }
    while (follower.log.size() < leader.log.size()) {
        follower.log.push_back(leader.log[follower.log.size()]);
    }
    follower.term = leader.term;
    follower.commit_index = leader.commit_index;
    applyCommitted(follower);
}

bool ReliablePipeline::appendAndCommitToMajority(LogOp op, const PipelineMessage& msg)
{
    if (leader_id_ < 0 || !replicas_[static_cast<size_t>(leader_id_)].alive) {
        if (!electNewLeader()) {
            return false;
        }
    }
    if (aliveQuorumNodes() < 2) {
        return false;
    }
    Replica& leader = replicas_[static_cast<size_t>(leader_id_)];
    const uint64_t idx = leader.log.size() + 1;
    leader.log.push_back(RaftEntry{idx, leader.term, op, msg});

    size_t acks = 1;
    for (auto& r : replicas_) {
        if (r.id != leader_id_ && r.alive) {
            syncReplica(r, leader);
            ++acks;
        }
    }
    if (acks < 2) {
        return false;
    }
    leader.commit_index = idx;
    applyCommitted(leader);
    for (auto& r : replicas_) {
        if (r.id != leader_id_ && r.alive) {
            r.commit_index = leader.commit_index;
            applyCommitted(r);
        }
    }
    return true;
}

PublishStatus ReliablePipeline::publish(const PipelineMessage& msg,
                                        bool mandatory,
                                        bool drop_confirm_before_client)
{
    ++next_pub_seq_;
    bool routed = false;
    for (const auto& pat : topic_bindings_) {
        if (matchTopic(pat, msg.routing_key)) {
            routed = true;
            break;
        }
    }
    if (!routed) {
        if (mandatory) {
            returned_.push_back(msg);
            return PublishStatus::kReturnedUnroutable;
        }
        return PublishStatus::kDroppedUnroutable;
    }

    PipelineMessage routed_msg = msg;
    routed_msg.broker_seq = next_broker_seq_++;
    if (!appendAndCommitToMajority(LogOp::kEnqueue, routed_msg)) {
        return PublishStatus::kRejectedNoQuorum;
    }
    if (drop_confirm_before_client) {
        in_doubt_.push_back(msg);
        return PublishStatus::kInDoubtDisconnected;
    }
    return PublishStatus::kConfirmed;
}

std::vector<PipelineMessage> ReliablePipeline::reconnectPublisher()
{
    next_pub_seq_ = 1;
    std::vector<PipelineMessage> out;
    out.swap(in_doubt_);
    return out;
}

bool ReliablePipeline::deliverNext(LabDelivery& out_delivery)
{
    if (leader_id_ < 0 || !replicas_[static_cast<size_t>(leader_id_)].alive || consumers_.empty()) {
        return false;
    }
    Replica& leader = replicas_[static_cast<size_t>(leader_id_)];
    if (leader.ready.empty()) {
        return false;
    }

    for (size_t step = 0; step < consumers_.size(); ++step) {
        const size_t idx = (rr_cursor_ + step) % consumers_.size();
        ConsumerSlot& cs = consumers_[idx];
        if (cs.prefetch > 0 && cs.unacked.size() >= cs.prefetch) {
            continue;
        }
        PipelineMessage m = std::move(leader.ready.front());
        leader.ready.pop_front();
        ++m.delivery_count;

        // 对齐 rabbit_fifo.erl：将投递状态同步给存活 Follower，确保旧 Leader 宕机切主后新 Leader 仍知晓曾被投递过。
        for (auto& r : replicas_) {
            if (r.id != leader_id_ && r.alive) {
                for (auto& rm : r.ready) {
                    if (rm.broker_seq == m.broker_seq) {
                        rm.delivery_count = m.delivery_count;
                        rm.redelivered = true;
                        break;
                    }
                }
            }
        }

        const uint64_t tag = cs.next_tag++;
        cs.unacked.insert_or_assign(tag, m);
        cs.peak_unacked = std::max(cs.peak_unacked, cs.unacked.size());
        ++cs.delivered;
        rr_cursor_ = (idx + 1) % consumers_.size();

        out_delivery = LabDelivery{tag, cs.id, std::move(m)};
        return true;
    }
    return false;
}

bool ReliablePipeline::ack(const std::string& consumer_id, uint64_t delivery_tag)
{
    for (auto& cs : consumers_) {
        if (cs.id != consumer_id) {
            continue;
        }
        auto it = cs.unacked.find(delivery_tag);
        if (it == cs.unacked.end()) {
            return false;
        }
        const PipelineMessage msg = it->second;
        if (!appendAndCommitToMajority(LogOp::kSettleAck, msg)) {
            return false;
        }
        cs.unacked.erase(it);
        ++cs.acked;
        return true;
    }
    return false;
}

bool ReliablePipeline::nack(const std::string& consumer_id, uint64_t delivery_tag, bool requeue)
{
    if (leader_id_ < 0 || !replicas_[static_cast<size_t>(leader_id_)].alive) {
        return false;
    }
    Replica& leader = replicas_[static_cast<size_t>(leader_id_)];
    for (auto& cs : consumers_) {
        if (cs.id != consumer_id) {
            continue;
        }
        auto it = cs.unacked.find(delivery_tag);
        if (it == cs.unacked.end()) {
            return false;
        }
        PipelineMessage msg = std::move(it->second);
        cs.unacked.erase(it);

        if (!requeue || (delivery_limit_ > 0 && msg.delivery_count >= delivery_limit_)) {
            const std::string reason = requeue ? "delivery_limit" : "rejected";
            if (!appendAndCommitToMajority(LogOp::kSettleDeadLetter, msg)) {
                return false;
            }
            dlq_.push_back(DeadLetterItem{std::move(msg), "orders.q", reason, 1});
            return true;
        }
        msg.redelivered = true;
        leader.ready.push_front(std::move(msg));
        return true;
    }
    return false;
}

size_t ReliablePipeline::disconnectConsumer(const std::string& consumer_id)
{
    if (leader_id_ < 0 || !replicas_[static_cast<size_t>(leader_id_)].alive) {
        return 0;
    }
    Replica& leader = replicas_[static_cast<size_t>(leader_id_)];
    for (auto& cs : consumers_) {
        if (cs.id != consumer_id) {
            continue;
        }
        const size_t n = cs.unacked.size();
        for (auto it = cs.unacked.rbegin(); it != cs.unacked.rend(); ++it) {
            PipelineMessage m = it->second;
            m.redelivered = true;
            leader.ready.push_front(std::move(m));
        }
        cs.unacked.clear();
        return n;
    }
    return 0;
}

bool ReliablePipeline::electNewLeader()
{
    if (aliveQuorumNodes() < 2) {
        leader_id_ = -1;
        return false;
    }
    int best = -1;
    for (const auto& r : replicas_) {
        if (!r.alive) {
            continue;
        }
        if (best < 0 || r.commit_index > replicas_[static_cast<size_t>(best)].commit_index) {
            best = r.id;
        }
    }
    if (best < 0) {
        return false;
    }
    const uint64_t new_term = currentTerm() + 1;
    leader_id_ = best;
    Replica& new_leader = replicas_[static_cast<size_t>(leader_id_)];
    new_leader.term = new_term;
    applyCommitted(new_leader);

    // 切主时，之前未进入 Raft 已提交 ACK 日志的在途投递必须在当前 Leader 重新放回就绪队列。
    for (auto& cs : consumers_) {
        for (auto it = cs.unacked.rbegin(); it != cs.unacked.rend(); ++it) {
            PipelineMessage m = it->second;
            if (new_leader.settled_seqs.count(m.broker_seq) == 0) {
                m.redelivered = true;
                bool already_ready = false;
                for (const auto& qm : new_leader.ready) {
                    if (qm.broker_seq == m.broker_seq) {
                        already_ready = true;
                        break;
                    }
                }
                if (!already_ready) {
                    new_leader.ready.push_front(std::move(m));
                }
            }
        }
        cs.unacked.clear();
    }

    for (auto& r : replicas_) {
        if (r.id != leader_id_ && r.alive) {
            syncReplica(r, new_leader);
        }
    }
    return true;
}

void ReliablePipeline::crashQuorumNode(int node_id)
{
    replicas_.at(static_cast<size_t>(node_id)).alive = false;
    if (leader_id_ == node_id) {
        leader_id_ = -1;
        electNewLeader();
    }
}

void ReliablePipeline::recoverQuorumNode(int node_id)
{
    Replica& r = replicas_.at(static_cast<size_t>(node_id));
    r.alive = true;
    if (leader_id_ >= 0 && replicas_[static_cast<size_t>(leader_id_)].alive) {
        syncReplica(r, replicas_[static_cast<size_t>(leader_id_)]);
    } else {
        electNewLeader();
    }
}

size_t ReliablePipeline::aliveQuorumNodes() const
{
    size_t cnt = 0;
    for (const auto& r : replicas_) {
        if (r.alive) {
            ++cnt;
        }
    }
    return cnt;
}

uint64_t ReliablePipeline::currentTerm() const
{
    if (leader_id_ >= 0 && replicas_[static_cast<size_t>(leader_id_)].alive) {
        return replicas_[static_cast<size_t>(leader_id_)].term;
    }
    uint64_t t = 0;
    for (const auto& r : replicas_) {
        t = std::max(t, r.term);
    }
    return t;
}

size_t ReliablePipeline::readyCount() const
{
    if (leader_id_ < 0) {
        return 0;
    }
    return replicas_[static_cast<size_t>(leader_id_)].ready.size();
}

size_t ReliablePipeline::totalUnackedCount() const
{
    size_t total = 0;
    for (const auto& cs : consumers_) {
        total += cs.unacked.size();
    }
    return total;
}

LabConsumerStats ReliablePipeline::consumerStats(const std::string& consumer_id) const
{
    for (const auto& cs : consumers_) {
        if (cs.id == consumer_id) {
            return LabConsumerStats{
                cs.id,
                cs.prefetch,
                cs.unacked.size(),
                cs.peak_unacked,
                cs.delivered,
                cs.acked
            };
        }
    }
    throw std::runtime_error("unknown consumer: " + consumer_id);
}
