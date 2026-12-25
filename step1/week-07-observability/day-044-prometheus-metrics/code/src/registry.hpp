// registry.hpp
//
// Prometheus MetricsRegistry（基数上限保护 + 规范化标签 + 文本暴露格式）与 RED 封装。

#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "common.hpp"
#include "metrics.hpp"

namespace archdesign {

std::string canonical_labels(const Labels& labels);

class MetricsRegistry {
public:
    explicit MetricsRegistry(std::size_t max_series_per_metric = 100);

    Counter& counter(const std::string& name, const std::string& help, const Labels& labels = {});
    Gauge& gauge(const std::string& name, const std::string& help, const Labels& labels = {});
    Histogram& histogram(const std::string& name, const std::string& help,
                         const std::vector<double>& buckets, const Labels& labels = {});

    std::string scrape() const;
    std::size_t series_count(const std::string& name) const;
    std::uint64_t cardinality_overflows() const;

private:
    struct MetricFamily {
        MetricType type = MetricType::Counter;
        std::string help;
        std::map<std::string, std::pair<Labels, std::unique_ptr<Counter>>> counters;
        std::map<std::string, std::pair<Labels, std::unique_ptr<Gauge>>> gauges;
        std::map<std::string, std::pair<Labels, std::unique_ptr<Histogram>>> histograms;
    };

    Labels guard_cardinality(MetricFamily& fam, std::size_t current_size, const Labels& labels);

    std::size_t max_series_per_metric_;
    std::uint64_t cardinality_overflows_ = 0;
    std::map<std::string, MetricFamily> families_;
};

class RedMetrics {
public:
    RedMetrics(MetricsRegistry& reg, std::string service, std::vector<double> latency_buckets);

    void record_request(const std::string& route, bool error, double latency_ms,
                        std::optional<Exemplar> ex = std::nullopt);

private:
    MetricsRegistry& reg_;
    std::string service_;
    std::vector<double> buckets_;
};

}  // namespace archdesign
