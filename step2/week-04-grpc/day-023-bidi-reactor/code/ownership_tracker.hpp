#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

enum class Owner {
    kApplication,
    kRuntimeReadBorrow,
    kRuntimeWriteBorrow
};

const char* ownerName(Owner owner);

enum class ViolationKind {
    kDoubleStartRead,
    kDoubleStartWrite,
    kWriteAfterHalfCloseOrFinish,
    kBufferMutatedWhileLent,
    kAddHoldAfterStartCall,
    kRemoveHoldUnderflow,
    kFinishAfterFinish
};

const char* violationKindName(ViolationKind kind);

struct OwnershipEvent {
    uint64_t seq = 0;
    std::string side;
    std::string action;
    uint64_t msg_id = 0;
    std::string transition;
    int active_ops = 0;
    int holds = 0;
    std::string detail;
};

struct ViolationRecord {
    uint64_t seq = 0;
    std::string side;
    ViolationKind kind;
    std::string detail;
};

class OwnershipTracker;

// 受追踪的消息缓冲区：只要处于 RUNTIME_READ / RUNTIME_WRITE 借用期，调用方不得改写其内容。
struct OwnedMessage {
    uint64_t id = 0;
    std::string payload;
    Owner owner = Owner::kApplication;
    OwnershipTracker* tracker = nullptr;
    std::string side = "app";

    bool mutate(std::string new_payload);
};

// 记录全双工 Reactor 的所有权流转、并发读写水位、OnDone 屏障与违规拦截。
class OwnershipTracker {
public:
    void recordEvent(std::string side,
                     std::string action,
                     uint64_t msg_id,
                     std::string transition,
                     int active_ops,
                     int holds,
                     std::string detail = "");

    void recordViolation(std::string side, ViolationKind kind, std::string detail);

    void onBorrowBegin(const std::string& side, bool is_read);
    void onBorrowEnd(const std::string& side, bool is_read);
    void markDone(const std::string& side);

    int maxConcurrentReadsPerSide() const;
    int maxConcurrentWritesPerSide() const;
    size_t violationCount() const;
    size_t countViolation(ViolationKind kind) const;
    size_t eventsAfterOnDone() const;
    std::vector<OwnershipEvent> events() const;
    std::vector<ViolationRecord> violations() const;

private:
    mutable std::mutex mu_;
    uint64_t next_seq_ = 1;
    std::vector<OwnershipEvent> events_;
    std::vector<ViolationRecord> violations_;

    int client_reads_ = 0;
    int server_reads_ = 0;
    int client_writes_ = 0;
    int server_writes_ = 0;
    int max_reads_per_side_ = 0;
    int max_writes_per_side_ = 0;
    uint64_t client_done_seq_ = 0;
    uint64_t server_done_seq_ = 0;
};
