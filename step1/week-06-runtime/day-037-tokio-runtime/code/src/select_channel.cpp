#include "select_channel.hpp"

#include <utility>

namespace archdesign {

SelectRace::SelectRace(SelectBranch a, SelectBranch b) : a_(std::move(a)), b_(std::move(b)) {}

PollStatus SelectRace::poll(PollContext& ctx) {
    if (winner_ != 0) return PollStatus::Ready;
    if (cancelled_) return PollStatus::Cancelled;

    if (a_.poll && a_.poll(ctx) == PollStatus::Ready) {
        winner_ = 1;
        auto cb = std::move(b_.on_cancel);
        b_.poll = {};
        if (cb) cb();
        return PollStatus::Ready;
    }

    if (b_.poll && b_.poll(ctx) == PollStatus::Ready) {
        winner_ = 2;
        auto cb = std::move(a_.on_cancel);
        a_.poll = {};
        if (cb) cb();
        return PollStatus::Ready;
    }

    return PollStatus::Pending;
}

void SelectRace::cancel() {
    if (winner_ != 0 || cancelled_) return;
    cancelled_ = true;
    auto cba = std::move(a_.on_cancel);
    auto cbb = std::move(b_.on_cancel);
    a_.poll = {};
    b_.poll = {};
    if (cba) cba();
    if (cbb) cbb();
}

int SelectRace::winner() const { return winner_; }

PollStatus UnsafeFrameReader::poll_frame(std::deque<char>& stream, std::size_t frame_len,
                                         std::string& out) {
    while (!stream.empty() && internal_partial_.size() < frame_len) {
        internal_partial_.push_back(stream.front());
        stream.pop_front();
    }
    if (internal_partial_.size() == frame_len) {
        out = std::move(internal_partial_);
        internal_partial_.clear();
        return PollStatus::Ready;
    }
    return PollStatus::Pending;
}

void UnsafeFrameReader::drop_on_cancel() { internal_partial_.clear(); }

PollStatus CancelSafeFrameReader::poll_frame(std::deque<char>& stream, std::size_t frame_len,
                                             std::string& external_buf, std::string& out) {
    while (!stream.empty() && external_buf.size() < frame_len) {
        external_buf.push_back(stream.front());
        stream.pop_front();
    }
    if (external_buf.size() == frame_len) {
        out = std::move(external_buf);
        external_buf.clear();
        return PollStatus::Ready;
    }
    return PollStatus::Pending;
}

}  // namespace archdesign
