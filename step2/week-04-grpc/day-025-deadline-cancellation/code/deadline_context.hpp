#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

enum class CallOutcome {
    kOk,
    kCancelled,
    kDeadlineExceeded
};

const char* callOutcomeName(CallOutcome outcome);

// 按 gRPC over HTTP/2 规范编解码 grpc-timeout 相对超时头（n/u/m/S/M/H，最多 8 位数字）。
// 使用相对预算而非绝对时间戳，避免跨机时钟偏移。
std::string encodeGrpcTimeout(std::chrono::nanoseconds remaining);
bool decodeGrpcTimeout(std::string_view header_value, std::chrono::nanoseconds& out_duration);

// 模拟 gRPC ClientContext / ServerContext 的时间预算与取消传播树：
// - 支持父 -> 子级联取消（模拟 RST_STREAM(CANCEL) 沿调用链下传）
// - 子调用的 deadline 严格收缩为 min(parent.deadline, now + local_cap)
// - 支持 LIFO 清理钩子（取消/超时/退出时仅触发一次，释放 DB 连接或临时缓冲）
class CallContext : public std::enable_shared_from_this<CallContext> {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    static std::shared_ptr<CallContext> createRoot(std::string hop_name,
                                                   std::chrono::milliseconds budget);

    // 派发到下一跳：先编码出站 grpc-timeout，再按对端解码后的相对预算与本地上限取 min。
    std::shared_ptr<CallContext> deriveChild(std::string child_hop_name,
                                             std::chrono::milliseconds local_cap,
                                             std::string& out_wire_timeout_header);

    // 显式取消（模拟客户端 TryCancel() -> RST_STREAM），并级联唤醒所有子上下文。
    void cancel(std::string reason = "client TryCancel");

    // 检查是否已过期或已取消；若是则触发清理并返回对应状态码。
    CallOutcome checkStatus();

    // 在当前上下文中模拟耗时 work_duration 的阻塞工作；
    // 若在 work_duration 完成前发生显式取消或达到 deadline，立刻被条件变量唤醒并执行清理。
    CallOutcome waitWorkOrInterrupt(std::chrono::milliseconds work_duration);

    void registerCleanup(std::function<void()> hook);
    void runCleanupsOnce();

    std::chrono::nanoseconds remainingBudget() const;
    bool isCancelled() const;
    bool isExpired() const;
    const std::string& hopName() const { return hop_name_; }
    TimePoint deadline() const { return deadline_; }

private:
    CallContext(std::string hop_name, TimePoint deadline);
    void propagateCancel(CallOutcome reason, std::string detail);

    std::string hop_name_;
    TimePoint deadline_;

    mutable std::mutex mu_;
    std::condition_variable cv_;
    CallOutcome state_ = CallOutcome::kOk;
    std::string reason_;
    bool cleanups_ran_ = false;
    std::vector<std::function<void()>> cleanups_;
    std::vector<std::weak_ptr<CallContext>> children_;
};
