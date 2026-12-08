#include "recorder.hpp"

#include <algorithm>

void Recorder::add(std::string kind, std::string conn, long tid) {
    {
        std::lock_guard lk(mu_);
        events_.push_back({std::move(kind), std::move(conn), tid});
    }
    cv_.notify_all();
}

std::vector<Event> Recorder::snapshot() const {
    std::lock_guard lk(mu_);
    return events_;
}

size_t Recorder::count(const std::string& kind) const {
    std::lock_guard lk(mu_);
    return std::count_if(events_.begin(), events_.end(),
                         [&](const Event& e) { return e.kind == kind; });
}

bool Recorder::waitCount(const std::string& kind, size_t n, std::chrono::milliseconds timeout) {
    std::unique_lock lk(mu_);
    return cv_.wait_for(lk, timeout, [&] {
        return std::count_if(events_.begin(), events_.end(),
                             [&](const Event& e) { return e.kind == kind; }) >= static_cast<long>(n);
    });
}

std::vector<long> Recorder::tidsOf(const std::string& kind, const std::string& conn) const {
    std::lock_guard lk(mu_);
    std::vector<long> out;
    for (const auto& e : events_) {
        if (e.kind == kind && e.conn == conn &&
            std::find(out.begin(), out.end(), e.tid) == out.end())
            out.push_back(e.tid);
    }
    return out;
}
