#include "admission.hpp"

#include <algorithm>
#include <cmath>

namespace archdesign {

AdmissionController::AdmissionController(const ServiceConfig& cfg)
    : limit_(cfg.initial_concurrency),
      min_limit_(cfg.min_concurrency),
      max_limit_(cfg.max_concurrency),
      alpha_(cfg.vegas_alpha),
      beta_(cfg.vegas_beta),
      critical_reserved_(std::max(0, cfg.critical_reserved_slots)) {}

bool AdmissionController::try_acquire(Priority priority) {
    const int hard_cap = std::max(1, static_cast<int>(std::floor(limit_)));
    int effective_cap = hard_cap;
    if (priority != Priority::Critical && hard_cap > critical_reserved_) {
        effective_cap = hard_cap - critical_reserved_;
    }
    if (in_flight_ >= effective_cap) {
        ++shed_count_;
        return false;
    }
    ++in_flight_;
    return true;
}

void AdmissionController::release(Ms rtt_ms) {
    if (in_flight_ > 0) --in_flight_;
    const Ms safe_rtt = std::max<Ms>(1, rtt_ms);
    if (min_rtt_ms_ == 0 || safe_rtt < min_rtt_ms_) min_rtt_ms_ = safe_rtt;

    const double queue =
        limit_ * (1.0 - static_cast<double>(min_rtt_ms_) / static_cast<double>(safe_rtt));
    if (queue < alpha_) {
        limit_ += 1.0;
    } else if (queue > beta_) {
        limit_ -= 1.0;
    }
    limit_ = std::clamp(limit_, min_limit_, max_limit_);
}

double AdmissionController::limit() const { return limit_; }
int AdmissionController::in_flight() const { return in_flight_; }
std::uint64_t AdmissionController::shed_count() const { return shed_count_; }

}  // namespace archdesign
