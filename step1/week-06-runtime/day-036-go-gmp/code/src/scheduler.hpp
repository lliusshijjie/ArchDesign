// scheduler.hpp
//
// 确定性 Go GMP 调度器：M:N 调度、globrunq 61 次公平检查、work stealing、
// spinning M 上限、sysmon 抢占、syscall handoffp 与 netpoller 非阻塞 I/O。

#pragma once

#include <deque>
#include <map>
#include <vector>

#include "common.hpp"
#include "netpoller.hpp"
#include "processor.hpp"

namespace archdesign {

class GmpScheduler {
public:
    explicit GmpScheduler(SchedulerConfig config = {});

    GId spawn(int work_ticks, PId preferred_p = -1);
    GId spawn_with_events(Goroutine spec, PId preferred_p = -1);

    void tick();
    int run_until_idle(int max_ticks = 10000);

    bool is_idle() const;
    const Goroutine& goroutine(GId id) const;
    const Processor& processor(PId id) const;
    const SchedulerMetrics& metrics() const;
    std::size_t global_queue_size() const;
    int m_count() const;
    int max_spinning_limit() const;
    Tick now_tick() const;

private:
    MId acquire_m();
    void release_m(MId m);
    void run_sysmon();
    void advance_syscalls();
    void enqueue_woken(GId gid);
    std::optional<GId> find_runnable(Processor& p, int& spinning_count);
    void execute_running(Processor& p);

    SchedulerConfig config_;
    SchedulerMetrics metrics_;
    Tick now_tick_ = 0;
    GId next_gid_ = 1;
    int next_mid_ = 0;
    std::deque<MId> idle_ms_;
    std::vector<Processor> ps_;
    std::deque<GId> globrunq_;
    std::map<GId, Goroutine> gs_;
    std::vector<GId> syscall_gs_;
    Netpoller netpoller_;
};

}  // namespace archdesign
