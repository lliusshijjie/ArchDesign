// processor.hpp
//
// Go P（Processor）：持有 runnext 高优先级槽、有界本地 runq、schedtick 与 work stealing。

#pragma once

#include <deque>
#include <optional>
#include <vector>

#include "common.hpp"

namespace archdesign {

class Processor {
public:
    Processor(PId id, std::size_t local_q_cap);

    // 返回 true 表示发生溢出，已将半数队列转移到 globrunq（runqputslow）。
    bool push_local(GId gid, std::deque<GId>& globrunq);
    void push_runq_tail(GId gid, std::deque<GId>& globrunq);
    std::optional<GId> pop_local();

    // 模拟 Go runqgrab：窃取 runq 前半部分（ceil(n/2)）。
    std::size_t steal_half(std::vector<GId>& out);

    PId id() const;
    PStatus status() const;
    void set_status(PStatus s);

    std::optional<GId> running_g() const;
    void set_running_g(std::optional<GId> gid);

    MId bound_m() const;
    void set_bound_m(MId m);

    int syscall_ticks() const;
    void reset_syscall_ticks();
    void inc_syscall_ticks();

    std::uint64_t schedtick() const;
    void inc_schedtick();

    std::optional<GId> runnext() const;
    std::size_t runq_size() const;
    std::size_t total_local_size() const;

private:
    void spill_half_to_global(GId extra, std::deque<GId>& globrunq);

    PId id_;
    std::size_t cap_;
    PStatus status_ = PStatus::Idle;
    MId bound_m_ = -1;
    std::optional<GId> running_g_;
    std::optional<GId> runnext_;
    std::deque<GId> runq_;
    int syscall_ticks_ = 0;
    std::uint64_t schedtick_ = 0;
};

}  // namespace archdesign
