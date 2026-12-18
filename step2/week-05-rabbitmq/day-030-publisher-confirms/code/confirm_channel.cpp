#include "confirm_channel.hpp"

#include <stdexcept>

const char* confirmEventKindName(ConfirmEventKind k)
{
    switch (k) {
    case ConfirmEventKind::kConfirmSelect:
        return "CONFIRM_SELECT";
    case ConfirmEventKind::kPublish:
        return "PUBLISH";
    case ConfirmEventKind::kBrokerPersist:
        return "BROKER_PERSIST";
    case ConfirmEventKind::kReturn:
        return "BASIC_RETURN";
    case ConfirmEventKind::kAck:
        return "BASIC_ACK";
    case ConfirmEventKind::kNack:
        return "BASIC_NACK";
    case ConfirmEventKind::kDisconnect:
        return "DISCONNECT";
    case ConfirmEventKind::kReconnect:
        return "RECONNECT";
    }
    return "UNKNOWN";
}

void ConfirmChannelSession::addRoutableKey(std::string key)
{
    routable_keys_.insert(std::move(key));
}

void ConfirmChannelSession::logEvent(ConfirmEventKind kind,
                                     uint64_t seq_no,
                                     std::string msg_id,
                                     bool multiple,
                                     std::string detail)
{
    events_.push_back(ConfirmEvent{
        next_step_++,
        kind,
        seq_no,
        std::move(msg_id),
        multiple,
        std::move(detail)
    });
}

void ConfirmChannelSession::confirmSelect()
{
    confirm_mode_ = true;
    next_seq_no_ = 1;
    logEvent(ConfirmEventKind::kConfirmSelect, 0, "", false, "seq_no reset to 1");
}

uint64_t ConfirmChannelSession::publish(const PublishItem& item, BrokerAction action)
{
    if (!connected_ || !confirm_mode_) {
        throw std::runtime_error("publish requires connected channel in confirm mode");
    }
    const uint64_t seq = next_seq_no_++;
    outstanding_.insert_or_assign(seq, item);
    logEvent(ConfirmEventKind::kPublish, seq, item.msg_id, false, item.routing_key);

    if (action == BrokerAction::kDropBeforePersist) {
        return seq;
    }

    const bool routable = routable_keys_.find(item.routing_key) != routable_keys_.end();
    if (!routable) {
        // 对齐 RabbitMQ 契约：无法路由且 mandatory=true 时，basic.return 必须严格先于 basic.ack 发出。
        if (item.mandatory) {
            returned_items_.push_back(item);
            logEvent(ConfirmEventKind::kReturn, seq, item.msg_id, false, "NO_ROUTE");
        }
        if (action == BrokerAction::kPersistAndAckNow) {
            brokerAck(seq, false);
        }
        return seq;
    }

    broker_persisted_ids_.push_back(item.msg_id);
    logEvent(ConfirmEventKind::kBrokerPersist, seq, item.msg_id, false, "persisted");

    if (action == BrokerAction::kPersistAndAckNow) {
        brokerAck(seq, false);
    } else if (action == BrokerAction::kPersistAndNack) {
        brokerNack(seq, false);
    }
    return seq;
}

void ConfirmChannelSession::brokerAck(uint64_t seq_no, bool multiple)
{
    if (!connected_) {
        return;
    }
    if (!multiple) {
        auto it = outstanding_.find(seq_no);
        if (it != outstanding_.end()) {
            logEvent(ConfirmEventKind::kAck, seq_no, it->second.msg_id, false);
            outstanding_.erase(it);
        }
        return;
    }
    std::string settled_ids;
    auto it = outstanding_.begin();
    while (it != outstanding_.end() && it->first <= seq_no) {
        if (!settled_ids.empty()) {
            settled_ids += ",";
        }
        settled_ids += it->second.msg_id;
        it = outstanding_.erase(it);
    }
    if (!settled_ids.empty()) {
        logEvent(ConfirmEventKind::kAck, seq_no, settled_ids, true, "cumulative");
    }
}

void ConfirmChannelSession::brokerNack(uint64_t seq_no, bool multiple)
{
    if (!connected_) {
        return;
    }
    if (!multiple) {
        auto it = outstanding_.find(seq_no);
        if (it != outstanding_.end()) {
            nacked_items_.push_back(it->second);
            logEvent(ConfirmEventKind::kNack, seq_no, it->second.msg_id, false);
            outstanding_.erase(it);
        }
        return;
    }
    std::string nacked_ids;
    auto it = outstanding_.begin();
    while (it != outstanding_.end() && it->first <= seq_no) {
        if (!nacked_ids.empty()) {
            nacked_ids += ",";
        }
        nacked_ids += it->second.msg_id;
        nacked_items_.push_back(it->second);
        it = outstanding_.erase(it);
    }
    if (!nacked_ids.empty()) {
        logEvent(ConfirmEventKind::kNack, seq_no, nacked_ids, true, "cumulative");
    }
}

std::vector<PublishItem> ConfirmChannelSession::simulateDisconnect()
{
    connected_ = false;
    std::vector<PublishItem> in_doubt;
    in_doubt.reserve(outstanding_.size());
    for (const auto& [seq, item] : outstanding_) {
        (void)seq;
        in_doubt.push_back(item);
    }
    outstanding_.clear();
    logEvent(ConfirmEventKind::kDisconnect,
             0,
             "",
             false,
             "in_doubt=" + std::to_string(in_doubt.size()));
    return in_doubt;
}

void ConfirmChannelSession::reconnectAndSelect()
{
    connected_ = true;
    logEvent(ConfirmEventKind::kReconnect, 0, "", false);
    confirmSelect();
}
