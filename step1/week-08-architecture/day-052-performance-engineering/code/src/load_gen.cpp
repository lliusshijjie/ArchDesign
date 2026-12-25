// load_gen.cpp
//
// Day 52 闭环/开环负载生成器实现。

#include "load_gen.hpp"

#include <algorithm>

namespace archdesign {

namespace {

double compute_service_ms(const ServerModel& model, double start_ms, double& next_stall_ms) {
    if (model.stall_every_ms > 0.0 && model.stall_duration_ms > 0.0 &&
        start_ms >= next_stall_ms) {
        while (next_stall_ms <= start_ms) {
            next_stall_ms += model.stall_every_ms;
        }
        return model.base_service_ms + model.stall_duration_ms;
    }
    return model.base_service_ms;
}

}  // namespace

std::vector<double> run_closed_loop(const ServerModel& model, double arrival_interval_ms,
                                    double total_duration_ms) {
    std::vector<double> latencies;
    if (arrival_interval_ms <= 0.0 || total_duration_ms <= 0.0) {
        return latencies;
    }
    double now_ms = 0.0;
    double next_stall_ms = model.stall_every_ms;
    while (now_ms < total_duration_ms) {
        const double service = compute_service_ms(model, now_ms, next_stall_ms);
        // 闭环：仅统计 service，且下一个请求等当前完成 + interval 才发出，忽略停顿期间的排队请求。
        latencies.push_back(service);
        now_ms += std::max(service, arrival_interval_ms);
    }
    return latencies;
}

std::vector<double> run_open_loop(const ServerModel& model, double arrival_interval_ms,
                                  double total_duration_ms) {
    std::vector<double> latencies;
    if (arrival_interval_ms <= 0.0 || total_duration_ms <= 0.0) {
        return latencies;
    }
    double server_free_ms = 0.0;
    double next_stall_ms = model.stall_every_ms;
    for (double scheduled = 0.0; scheduled < total_duration_ms; scheduled += arrival_interval_ms) {
        const double start = std::max(scheduled, server_free_ms);
        const double service = compute_service_ms(model, start, next_stall_ms);
        const double finish = start + service;
        server_free_ms = finish;
        // 开环：记录真实端到端延迟 = 完成时间 - 预定到达时间。
        latencies.push_back(finish - scheduled);
    }
    return latencies;
}

}  // namespace archdesign
