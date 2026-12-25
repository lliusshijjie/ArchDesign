// adaptive_limiter.hpp
//
// 自适应并发限制器：Vegas 与 Gradient（基于 RTT 变化与 Little's Law）。

#pragma once

#include <cstdint>

#include "common.hpp"

namespace archdesign {

class VegasLimiter {
public:
    explicit VegasLimiter(VegasConfig config = {});

    bool try_acquire();
    void on_complete(Ms rtt_ms);

    double limit() const;
    int in_flight() const;
    Ms min_rtt_ms() const;
    std::uint64_t rejected_count() const;

private:
    VegasConfig config_;
    double limit_;
    int in_flight_ = 0;
    Ms min_rtt_ms_ = 0;
    std::uint64_t rejected_count_ = 0;
};

class GradientLimiter {
public:
    explicit GradientLimiter(GradientConfig config = {});

    bool try_acquire();
    void on_complete(Ms rtt_ms);

    double limit() const;
    int in_flight() const;
    Ms min_rtt_ms() const;
    std::uint64_t rejected_count() const;

private:
    GradientConfig config_;
    double limit_;
    int in_flight_ = 0;
    Ms min_rtt_ms_ = 0;
    std::uint64_t rejected_count_ = 0;
};

}  // namespace archdesign
