#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <vector>

enum class ConfirmEventKind {
    kConfirmSelect,
    kPublish,
    kBrokerPersist,
    kReturn,
    kAck,
    kNack,
    kDisconnect,
    kReconnect
};

const char* confirmEventKindName(ConfirmEventKind k);

struct ConfirmEvent {
    uint64_t step = 0;
    ConfirmEventKind kind;
    uint64_t seq_no = 0;
    std::string msg_id;
    bool multiple = false;
    std::string detail;
};

struct PublishItem {
    std::string msg_id;
    std::string routing_key;
    std::string payload;
    bool mandatory = false;
};

enum class BrokerAction {
    kPersistAndAckNow,
    kPersistHoldAck,   // 模拟已落盘但 Confirm 尚未回传到客户端（用来制造断连 in-doubt）
    kPersistAndNack,   // 模拟 Broker 内部故障触发 basic.nack
    kDropBeforePersist // 模拟 TCP 写缓冲或链路在到达 Broker 前丢失
};

// 模拟开启 confirm.select 的发布通道与 Broker（对应 rabbit_channel.erl）。
class ConfirmChannelSession {
public:
    void addRoutableKey(std::string key);
    void confirmSelect();

    // 发布一条消息，返回本次分配的单调递增 publish_seq_no（每条 channel 从 1 开始）。
    uint64_t publish(const PublishItem& item, BrokerAction action = BrokerAction::kPersistAndAckNow);

    // 投递 Broker 侧暂存或显式的确认信号。
    void brokerAck(uint64_t seq_no, bool multiple);
    void brokerNack(uint64_t seq_no, bool multiple);

    // 模拟连接中断：把当前尚未收到 ack/nack 的消息转入 in_doubt，并重置连接态；
    // 重连并重新 confirmSelect() 后，publish_seq_no 从 1 重新计数。
    std::vector<PublishItem> simulateDisconnect();
    void reconnectAndSelect();

    size_t outstandingCount() const { return outstanding_.size(); }
    const std::vector<PublishItem>& returnedItems() const { return returned_items_; }
    const std::vector<PublishItem>& nackedItems() const { return nacked_items_; }
    const std::vector<std::string>& brokerPersistedLog() const { return broker_persisted_ids_; }
    const std::vector<ConfirmEvent>& eventLog() const { return events_; }
    uint64_t nextSeqNo() const { return next_seq_no_; }

private:
    void logEvent(ConfirmEventKind kind,
                  uint64_t seq_no,
                  std::string msg_id,
                  bool multiple,
                  std::string detail = "");

    bool confirm_mode_ = false;
    bool connected_ = true;
    uint64_t next_seq_no_ = 1;
    uint64_t next_step_ = 1;

    std::set<std::string> routable_keys_;
    std::map<uint64_t, PublishItem> outstanding_;
    std::vector<PublishItem> returned_items_;
    std::vector<PublishItem> nacked_items_;
    std::vector<std::string> broker_persisted_ids_;
    std::vector<ConfirmEvent> events_;
};
