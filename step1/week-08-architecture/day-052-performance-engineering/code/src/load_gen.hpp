// load_gen.hpp
//
// Day 52 协调省略（Coordinated Omission）实验：闭环 vs 开环负载生成器。

#pragma once

#include <vector>

#include "common.hpp"

namespace archdesign {

struct ServerModel {
    double base_service_ms = 2.0;
    double stall_every_ms = 0.0;
    double stall_duration_ms = 0.0;
};

std::vector<double> run_closed_loop(const ServerModel& model, double arrival_interval_ms,
                                    double total_duration_ms);
std::vector<double> run_open_loop(const ServerModel& model, double arrival_interval_ms,
                                  double total_duration_ms);

}  // namespace archdesign
