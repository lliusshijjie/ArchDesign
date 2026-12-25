// common.hpp
//
// Prometheus Metrics 最小类型：Labels、Exemplar、MetricType。

#pragma once

#include <cstdint>
#include <map>
#include <string>

namespace archdesign {

using Ms = std::int64_t;
using Labels = std::map<std::string, std::string>;

struct Exemplar {
    std::string trace_id;
    double value = 0.0;
    Ms timestamp_ms = 0;
};

enum class MetricType {
    Counter,
    Gauge,
    Histogram
};

}  // namespace archdesign
