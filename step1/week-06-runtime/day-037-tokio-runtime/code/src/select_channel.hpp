// select_channel.hpp
//
// 取消安全原语：AsyncChannel、SelectRace（先就绪者胜并 drop 另一分支），
// 以及 UnsafeFrameReader vs CancelSafeFrameReader 对照。

#pragma once

#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "runtime.hpp"

namespace archdesign {

template <typename T>
class AsyncChannel {
public:
    explicit AsyncChannel(std::size_t capacity = 16) : cap_(capacity == 0 ? 1 : capacity) {}

    bool try_send(AsyncRuntime& rt, T value) {
        if (queue_.size() >= cap_) return false;
        queue_.push_back(std::move(value));
        if (!waiters_.empty()) {
            const TaskId w = waiters_.front();
            waiters_.pop_front();
            rt.wake(w);
        }
        return true;
    }

    // 取消安全：仅在数据立即就绪时弹出，被 cancel 不会丢数据。
    PollStatus poll_recv(PollContext& ctx, std::optional<T>& out) {
        if (!queue_.empty()) {
            out = std::move(queue_.front());
            queue_.pop_front();
            return PollStatus::Ready;
        }
        waiters_.push_back(ctx.self);
        return PollStatus::Pending;
    }

    std::size_t size() const { return queue_.size(); }

private:
    std::size_t cap_;
    std::deque<T> queue_;
    std::deque<TaskId> waiters_;
};

struct SelectBranch {
    std::function<PollStatus(PollContext&)> poll;
    std::function<void()> on_cancel;
};

// 模拟 Tokio `select!`: 先 Ready 的分支胜出，立即取消（drop）另一分支。
class SelectRace {
public:
    SelectRace(SelectBranch a, SelectBranch b);
    PollStatus poll(PollContext& ctx);
    void cancel();
    int winner() const;  // 0=未决, 1=A, 2=B

private:
    SelectBranch a_;
    SelectBranch b_;
    int winner_ = 0;
    bool cancelled_ = false;
};

// 反例：把半帧缓冲放在临时 Future 内部，被 select! 取消时会丢失已读字节。
class UnsafeFrameReader {
public:
    PollStatus poll_frame(std::deque<char>& stream, std::size_t frame_len, std::string& out);
    void drop_on_cancel();

private:
    std::string internal_partial_;
};

// 正例：把半帧缓冲放在 Future 外部，被 select! 取消重试也不会丢字节。
class CancelSafeFrameReader {
public:
    PollStatus poll_frame(std::deque<char>& stream, std::size_t frame_len,
                          std::string& external_buf, std::string& out);
};

}  // namespace archdesign
