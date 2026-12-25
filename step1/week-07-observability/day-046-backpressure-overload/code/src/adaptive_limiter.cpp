#include "adaptive_limiter.hpp"

#include <algorithm>
#include <cmath>

namespace archdesign {

VegasLimiter::VegasLimiter(VegasConfig config) : config_(config), limit_(config.initial_limit) {}

bool VegasLimiter::try_acquire() {
    if (in_flight_ >= static_cast<int>(std::floor(limit_))) {
        ++rejected_count_;
        return false;
    }
    ++in_flight_;
    return true;
}

void VegasLimiter::on_complete(Ms rtt_ms) {
    if (in_flight_ > 0) --in_flight_;
    const Ms safe_rtt = std::max<Ms>(1, rtt_ms);
    if (min_rtt_ms_ == 0 || safe_rtt < min_rtt_ms_) {
        min_rtt_ms_ = safe_rtt;
    }

    const double est_queue =
        limit_ * (1.0 - static_cast<double>(min_rtt_ms_) / static_cast<double>(safe_rtt));
    if (est_queue < config_.alpha) {
        limit_ += 1.0;
    } else if (est_queue > config_.beta) {
        limit_ -= 1.0;
    }
    limit_ = std::clamp(limit_, config_.min_limit, config_.max_limit);
}

double VegasLimiter::limit() const { return limit_; }
int VegasLimiter::in_flight() const { return in_flight_; }
Ms VegasLimiter::min_rtt_ms() const { return min_rtt_ms_; }
std::uint64_t VegasLimiter::rejected_count() const { return rejected_count_; }

GradientLimiter::GradientLimiter(GradientConfig config)
    : config_(config), limit_(config.initial_limit) {}

bool GradientLimiter::try_acquire() {
    if (in_flight_ >= static_cast<int>(std::floor(limit_))) {
        ++rejected_count_;
        return false;
    }
    ++in_flight_;
    return true;
}

void GradientLimiter::on_complete(Ms rtt_ms) {
    if (in_flight_ > 0) --in_flight_;
    const Ms safe_rtt = std::max<Ms>(1, rtt_ms);
    if (min_rtt_ms_ == 0 || safe_rtt < min_rtt_ms_) {
        min_rtt_ms_ = safe_rtt;
    }

    const double gradient =
        std::clamp(static_cast<double>(min_rtt_ms_) / static_cast<double>(safe_rtt), 0.5, 1.0);
    const double target = limit_ * gradient + config_.queue_allowance;
    limit_ = limit_ * (1.0 - config_.smoothing) + config_.smoothing * target;
    limit_ = std::clamp(limit_, config_.min_limit, config_.max_limit);
}

double GradientLimiter::limit() const { return limit_; }
int GradientLimiter::in_flight() const { return in_flight_; }
Ms GradientLimiter::min_rtt_ms() const { return min_rtt_ms_; }
std::uint64_t GradientLimiter::rejected_count() const { return rejected_count_; }

}  // namespace archdesign
