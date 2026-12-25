// admission.hpp
//
// 自适应准入控制（Vegas RTT 反馈 + Critical 预留配额，优先丢弃 BestEffort）。

#pragma once

#include <cstdint>

#include "common.hpp"

namespace archdesign {

class AdmissionController {
public:
    explicit AdmissionController(const ServiceConfig& cfg);

    bool try_acquire(Priority priority);
    void release(Ms rtt_ms);

    double limit() const;
    int in_flight() const;
    std::uint64_t shed_count() const;

private:
    double limit_;
    double min_limit_;
    double max_limit_;
    double alpha_;
    double beta_;
    int critical_reserved_;
    int in_flight_ = 0;
    Ms min_rtt_ms_ = 0;
    std::uint64_t shed_count_ = 0;
};

}  // namespace archdesign
