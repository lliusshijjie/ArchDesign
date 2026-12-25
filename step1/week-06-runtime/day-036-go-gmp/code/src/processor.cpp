#include "processor.hpp"

#include <algorithm>

namespace archdesign {

Processor::Processor(PId id, std::size_t local_q_cap)
    : id_(id), cap_(std::max<std::size_t>(1, local_q_cap)) {}

bool Processor::push_local(GId gid, std::deque<GId>& globrunq) {
    if (!runnext_.has_value()) {
        runnext_ = gid;
        return false;
    }
    const GId old_next = *runnext_;
    runnext_ = gid;
    if (runq_.size() < cap_) {
        runq_.push_back(old_next);
        return false;
    }
    spill_half_to_global(old_next, globrunq);
    return true;
}

void Processor::push_runq_tail(GId gid, std::deque<GId>& globrunq) {
    if (runq_.size() < cap_) {
        runq_.push_back(gid);
        return;
    }
    spill_half_to_global(gid, globrunq);
}

std::optional<GId> Processor::pop_local() {
    if (runnext_.has_value()) {
        const GId gid = *runnext_;
        runnext_.reset();
        return gid;
    }
    if (runq_.empty()) return std::nullopt;
    const GId gid = runq_.front();
    runq_.pop_front();
    return gid;
}

std::size_t Processor::steal_half(std::vector<GId>& out) {
    if (runq_.empty()) return 0;
    const std::size_t n = (runq_.size() + 1) / 2;
    for (std::size_t i = 0; i < n; ++i) {
        out.push_back(runq_.front());
        runq_.pop_front();
    }
    return n;
}

void Processor::spill_half_to_global(GId extra, std::deque<GId>& globrunq) {
    const std::size_t half = std::max<std::size_t>(1, runq_.size() / 2);
    for (std::size_t i = 0; i < half && !runq_.empty(); ++i) {
        globrunq.push_back(runq_.front());
        runq_.pop_front();
    }
    globrunq.push_back(extra);
}

PId Processor::id() const { return id_; }
PStatus Processor::status() const { return status_; }
void Processor::set_status(PStatus s) { status_ = s; }
std::optional<GId> Processor::running_g() const { return running_g_; }
void Processor::set_running_g(std::optional<GId> gid) { running_g_ = gid; }
MId Processor::bound_m() const { return bound_m_; }
void Processor::set_bound_m(MId m) { bound_m_ = m; }
int Processor::syscall_ticks() const { return syscall_ticks_; }
void Processor::reset_syscall_ticks() { syscall_ticks_ = 0; }
void Processor::inc_syscall_ticks() { ++syscall_ticks_; }
std::uint64_t Processor::schedtick() const { return schedtick_; }
void Processor::inc_schedtick() { ++schedtick_; }
std::optional<GId> Processor::runnext() const { return runnext_; }
std::size_t Processor::runq_size() const { return runq_.size(); }
std::size_t Processor::total_local_size() const {
    return runq_.size() + (runnext_.has_value() ? 1 : 0);
}

}  // namespace archdesign
