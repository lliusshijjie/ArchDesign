#include "deadline_context.hpp"

#include <algorithm>

const char* callOutcomeName(CallOutcome outcome)
{
    switch (outcome) {
    case CallOutcome::kOk:
        return "OK";
    case CallOutcome::kCancelled:
        return "CANCELLED";
    case CallOutcome::kDeadlineExceeded:
        return "DEADLINE_EXCEEDED";
    }
    return "UNKNOWN";
}

std::string encodeGrpcTimeout(std::chrono::nanoseconds remaining)
{
    constexpr int64_t kMax8Digits = 99999999LL;
    const int64_t ns = remaining.count();
    if (ns <= 0) {
        return "0n";
    }

    auto ceilDiv = [](int64_t a, int64_t b) { return (a + b - 1) / b; };

    if (ns <= kMax8Digits) {
        return std::to_string(ns) + "n";
    }
    const int64_t us = ceilDiv(ns, 1000LL);
    if (us <= kMax8Digits) {
        return std::to_string(us) + "u";
    }
    const int64_t ms = ceilDiv(ns, 1000000LL);
    if (ms <= kMax8Digits) {
        return std::to_string(ms) + "m";
    }
    const int64_t sec = ceilDiv(ns, 1000000000LL);
    if (sec <= kMax8Digits) {
        return std::to_string(sec) + "S";
    }
    const int64_t min = ceilDiv(sec, 60LL);
    if (min <= kMax8Digits) {
        return std::to_string(min) + "M";
    }
    const int64_t hrs = std::min(ceilDiv(min, 60LL), kMax8Digits);
    return std::to_string(hrs) + "H";
}

bool decodeGrpcTimeout(std::string_view header_value, std::chrono::nanoseconds& out_duration)
{
    if (header_value.size() < 2 || header_value.size() > 9) {
        return false;
    }
    const char unit = header_value.back();
    int64_t val = 0;
    for (size_t i = 0; i + 1 < header_value.size(); ++i) {
        const char ch = header_value[i];
        if (ch < '0' || ch > '9') {
            return false;
        }
        val = val * 10 + (ch - '0');
    }

    switch (unit) {
    case 'n':
        out_duration = std::chrono::nanoseconds(val);
        return true;
    case 'u':
        out_duration = std::chrono::microseconds(val);
        return true;
    case 'm':
        out_duration = std::chrono::milliseconds(val);
        return true;
    case 'S':
        out_duration = std::chrono::seconds(val);
        return true;
    case 'M':
        out_duration = std::chrono::minutes(val);
        return true;
    case 'H':
        out_duration = std::chrono::hours(val);
        return true;
    default:
        return false;
    }
}

CallContext::CallContext(std::string hop_name, TimePoint deadline)
    : hop_name_(std::move(hop_name)), deadline_(deadline) {}

std::shared_ptr<CallContext> CallContext::createRoot(std::string hop_name,
                                                     std::chrono::milliseconds budget)
{
    return std::shared_ptr<CallContext>(new CallContext(std::move(hop_name), Clock::now() + budget));
}

std::shared_ptr<CallContext> CallContext::deriveChild(std::string child_hop_name,
                                                      std::chrono::milliseconds local_cap,
                                                      std::string& out_wire_timeout_header)
{
    const auto now = Clock::now();
    const auto parent_rem = std::chrono::duration_cast<std::chrono::nanoseconds>(deadline_ - now);
    const auto cap_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(local_cap);
    const auto effective_rem = std::min(parent_rem, cap_ns);

    out_wire_timeout_header = encodeGrpcTimeout(effective_rem);

    std::chrono::nanoseconds decoded_rem{0};
    decodeGrpcTimeout(out_wire_timeout_header, decoded_rem);
    const auto child_deadline = std::min(deadline_, now + decoded_rem);

    auto child = std::shared_ptr<CallContext>(new CallContext(std::move(child_hop_name), child_deadline));

    CallOutcome parent_state = CallOutcome::kOk;
    std::string parent_reason;
    {
        std::lock_guard<std::mutex> lk(mu_);
        parent_state = state_;
        parent_reason = reason_;
        children_.push_back(child);
    }
    if (parent_state != CallOutcome::kOk) {
        child->propagateCancel(parent_state, parent_reason);
    }
    return child;
}

void CallContext::cancel(std::string reason)
{
    propagateCancel(CallOutcome::kCancelled, std::move(reason));
}

void CallContext::propagateCancel(CallOutcome reason, std::string detail)
{
    std::vector<std::shared_ptr<CallContext>> live_children;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (state_ != CallOutcome::kOk) {
            return;
        }
        state_ = reason;
        reason_ = std::move(detail);
        for (const auto& w : children_) {
            if (auto c = w.lock()) {
                live_children.push_back(std::move(c));
            }
        }
    }
    cv_.notify_all();
    for (auto& c : live_children) {
        c->propagateCancel(reason, "propagated from " + hop_name_);
    }
    runCleanupsOnce();
}

CallOutcome CallContext::checkStatus()
{
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (state_ != CallOutcome::kOk) {
            return state_;
        }
    }
    if (Clock::now() >= deadline_) {
        propagateCancel(CallOutcome::kDeadlineExceeded, "deadline expired");
        return CallOutcome::kDeadlineExceeded;
    }
    return CallOutcome::kOk;
}

CallOutcome CallContext::waitWorkOrInterrupt(std::chrono::milliseconds work_duration)
{
    const CallOutcome pre = checkStatus();
    if (pre != CallOutcome::kOk) {
        return pre;
    }

    const TimePoint work_done_at = Clock::now() + work_duration;
    const TimePoint wake_at = std::min(work_done_at, deadline_);

    {
        std::unique_lock<std::mutex> lk(mu_);
        cv_.wait_until(lk, wake_at, [&]() { return state_ != CallOutcome::kOk; });
        if (state_ != CallOutcome::kOk) {
            return state_;
        }
    }

    if (Clock::now() >= deadline_) {
        propagateCancel(CallOutcome::kDeadlineExceeded, "deadline expired during work");
        return CallOutcome::kDeadlineExceeded;
    }
    return CallOutcome::kOk;
}

void CallContext::registerCleanup(std::function<void()> hook)
{
    bool run_immediately = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (cleanups_ran_) {
            run_immediately = true;
        } else {
            cleanups_.push_back(std::move(hook));
        }
    }
    if (run_immediately) {
        hook();
    }
}

void CallContext::runCleanupsOnce()
{
    std::vector<std::function<void()>> to_run;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (cleanups_ran_) {
            return;
        }
        cleanups_ran_ = true;
        to_run.swap(cleanups_);
    }
    // 逆序（LIFO）释放资源，防止外层依赖内层已销毁对象。
    for (auto it = to_run.rbegin(); it != to_run.rend(); ++it) {
        (*it)();
    }
}

std::chrono::nanoseconds CallContext::remainingBudget() const
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(deadline_ - Clock::now());
}

bool CallContext::isCancelled() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return state_ == CallOutcome::kCancelled;
}

bool CallContext::isExpired() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return state_ == CallOutcome::kDeadlineExceeded || Clock::now() >= deadline_;
}
