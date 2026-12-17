#include "ownership_tracker.hpp"

#include <algorithm>

const char* ownerName(Owner owner)
{
    switch (owner) {
    case Owner::kApplication:
        return "APP";
    case Owner::kRuntimeReadBorrow:
        return "RUNTIME_READ";
    case Owner::kRuntimeWriteBorrow:
        return "RUNTIME_WRITE";
    }
    return "UNKNOWN";
}

const char* violationKindName(ViolationKind kind)
{
    switch (kind) {
    case ViolationKind::kDoubleStartRead:
        return "DOUBLE_START_READ";
    case ViolationKind::kDoubleStartWrite:
        return "DOUBLE_START_WRITE";
    case ViolationKind::kWriteAfterHalfCloseOrFinish:
        return "WRITE_AFTER_HALF_CLOSE_OR_FINISH";
    case ViolationKind::kBufferMutatedWhileLent:
        return "BUFFER_MUTATED_WHILE_LENT";
    case ViolationKind::kAddHoldAfterStartCall:
        return "ADD_HOLD_AFTER_START_CALL";
    case ViolationKind::kRemoveHoldUnderflow:
        return "REMOVE_HOLD_UNDERFLOW";
    case ViolationKind::kFinishAfterFinish:
        return "FINISH_AFTER_FINISH";
    }
    return "UNKNOWN";
}

bool OwnedMessage::mutate(std::string new_payload)
{
    if (owner != Owner::kApplication) {
        if (tracker != nullptr) {
            tracker->recordViolation(side,
                                     ViolationKind::kBufferMutatedWhileLent,
                                     std::string("attempted mutate while owned by ") + ownerName(owner));
        }
        return false;
    }
    payload = std::move(new_payload);
    return true;
}

void OwnershipTracker::recordEvent(std::string side,
                                   std::string action,
                                   uint64_t msg_id,
                                   std::string transition,
                                   int active_ops,
                                   int holds,
                                   std::string detail)
{
    std::lock_guard<std::mutex> lk(mu_);
    events_.push_back(OwnershipEvent{
        next_seq_++,
        std::move(side),
        std::move(action),
        msg_id,
        std::move(transition),
        active_ops,
        holds,
        std::move(detail)
    });
}

void OwnershipTracker::recordViolation(std::string side, ViolationKind kind, std::string detail)
{
    std::lock_guard<std::mutex> lk(mu_);
    violations_.push_back(ViolationRecord{
        next_seq_++,
        std::move(side),
        kind,
        std::move(detail)
    });
}

void OwnershipTracker::onBorrowBegin(const std::string& side, bool is_read)
{
    std::lock_guard<std::mutex> lk(mu_);
    if (is_read) {
        int& cnt = (side == "client") ? client_reads_ : server_reads_;
        ++cnt;
        max_reads_per_side_ = std::max(max_reads_per_side_, cnt);
    } else {
        int& cnt = (side == "client") ? client_writes_ : server_writes_;
        ++cnt;
        max_writes_per_side_ = std::max(max_writes_per_side_, cnt);
    }
}

void OwnershipTracker::onBorrowEnd(const std::string& side, bool is_read)
{
    std::lock_guard<std::mutex> lk(mu_);
    if (is_read) {
        int& cnt = (side == "client") ? client_reads_ : server_reads_;
        if (cnt > 0) {
            --cnt;
        }
    } else {
        int& cnt = (side == "client") ? client_writes_ : server_writes_;
        if (cnt > 0) {
            --cnt;
        }
    }
}

void OwnershipTracker::markDone(const std::string& side)
{
    std::lock_guard<std::mutex> lk(mu_);
    const uint64_t mark = next_seq_ - 1;
    if (side == "client") {
        client_done_seq_ = mark;
    } else if (side == "server") {
        server_done_seq_ = mark;
    }
}

int OwnershipTracker::maxConcurrentReadsPerSide() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return max_reads_per_side_;
}

int OwnershipTracker::maxConcurrentWritesPerSide() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return max_writes_per_side_;
}

size_t OwnershipTracker::violationCount() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return violations_.size();
}

size_t OwnershipTracker::countViolation(ViolationKind kind) const
{
    std::lock_guard<std::mutex> lk(mu_);
    size_t count = 0;
    for (const auto& v : violations_) {
        if (v.kind == kind) {
            ++count;
        }
    }
    return count;
}

size_t OwnershipTracker::eventsAfterOnDone() const
{
    std::lock_guard<std::mutex> lk(mu_);
    size_t count = 0;
    for (const auto& ev : events_) {
        if (ev.action == "ReactorDestroyed") {
            continue;
        }
        if (ev.side == "client" && client_done_seq_ > 0 && ev.seq > client_done_seq_) {
            ++count;
        }
        if (ev.side == "server" && server_done_seq_ > 0 && ev.seq > server_done_seq_) {
            ++count;
        }
    }
    return count;
}

std::vector<OwnershipEvent> OwnershipTracker::events() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return events_;
}

std::vector<ViolationRecord> OwnershipTracker::violations() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return violations_;
}
