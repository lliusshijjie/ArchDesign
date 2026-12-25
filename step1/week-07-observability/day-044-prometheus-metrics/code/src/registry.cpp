#include "registry.hpp"

#include <sstream>
#include <utility>

namespace archdesign {

namespace {

std::string format_labels_with_le(const Labels& labels, const std::string& le) {
    std::ostringstream oss;
    oss << '{';
    bool first = true;
    for (const auto& [k, v] : labels) {
        if (!first) oss << ',';
        first = false;
        oss << k << "=\"" << v << '"';
    }
    if (!le.empty()) {
        if (!first) oss << ',';
        oss << "le=\"" << le << '"';
    }
    oss << '}';
    return oss.str();
}

}  // namespace

std::string canonical_labels(const Labels& labels) {
    std::string key;
    bool first = true;
    for (const auto& [k, v] : labels) {
        if (!first) key.push_back(',');
        first = false;
        key += k;
        key.push_back('=');
        key += v;
    }
    return key;
}

MetricsRegistry::MetricsRegistry(std::size_t max_series_per_metric)
    : max_series_per_metric_(max_series_per_metric == 0 ? 1 : max_series_per_metric) {}

Labels MetricsRegistry::guard_cardinality(MetricFamily& fam, std::size_t current_size,
                                          const Labels& labels) {
    (void)fam;
    if (current_size >= max_series_per_metric_) {
        ++cardinality_overflows_;
        return Labels{{"__overflow__", "true"}};
    }
    return labels;
}

Counter& MetricsRegistry::counter(const std::string& name, const std::string& help,
                                  const Labels& labels) {
    MetricFamily& fam = families_[name];
    fam.type = MetricType::Counter;
    if (fam.help.empty()) fam.help = help;

    std::string key = canonical_labels(labels);
    auto it = fam.counters.find(key);
    if (it != fam.counters.end()) return *it->second.second;

    const Labels effective = guard_cardinality(fam, fam.counters.size(), labels);
    key = canonical_labels(effective);
    auto& entry = fam.counters[key];
    if (!entry.second) {
        entry.first = effective;
        entry.second = std::make_unique<Counter>();
    }
    return *entry.second;
}

Gauge& MetricsRegistry::gauge(const std::string& name, const std::string& help,
                              const Labels& labels) {
    MetricFamily& fam = families_[name];
    fam.type = MetricType::Gauge;
    if (fam.help.empty()) fam.help = help;

    std::string key = canonical_labels(labels);
    auto it = fam.gauges.find(key);
    if (it != fam.gauges.end()) return *it->second.second;

    const Labels effective = guard_cardinality(fam, fam.gauges.size(), labels);
    key = canonical_labels(effective);
    auto& entry = fam.gauges[key];
    if (!entry.second) {
        entry.first = effective;
        entry.second = std::make_unique<Gauge>();
    }
    return *entry.second;
}

Histogram& MetricsRegistry::histogram(const std::string& name, const std::string& help,
                                      const std::vector<double>& buckets, const Labels& labels) {
    MetricFamily& fam = families_[name];
    fam.type = MetricType::Histogram;
    if (fam.help.empty()) fam.help = help;

    std::string key = canonical_labels(labels);
    auto it = fam.histograms.find(key);
    if (it != fam.histograms.end()) return *it->second.second;

    const Labels effective = guard_cardinality(fam, fam.histograms.size(), labels);
    key = canonical_labels(effective);
    auto& entry = fam.histograms[key];
    if (!entry.second) {
        entry.first = effective;
        entry.second = std::make_unique<Histogram>(buckets);
    }
    return *entry.second;
}

std::string MetricsRegistry::scrape() const {
    std::ostringstream oss;
    for (const auto& [name, fam] : families_) {
        oss << "# HELP " << name << ' ' << fam.help << '\n';
        oss << "# TYPE " << name << ' ';
        if (fam.type == MetricType::Counter) {
            oss << "counter\n";
            for (const auto& [key, pair] : fam.counters) {
                oss << name;
                if (!pair.first.empty()) oss << format_labels_with_le(pair.first, "");
                oss << ' ' << pair.second->value() << '\n';
            }
        } else if (fam.type == MetricType::Gauge) {
            oss << "gauge\n";
            for (const auto& [key, pair] : fam.gauges) {
                oss << name;
                if (!pair.first.empty()) oss << format_labels_with_le(pair.first, "");
                oss << ' ' << pair.second->value() << '\n';
            }
        } else {
            oss << "histogram\n";
            for (const auto& [key, pair] : fam.histograms) {
                const auto& h = *pair.second;
                const auto& b = h.bounds();
                const auto& c = h.cumulative_buckets();
                const auto& ex = h.exemplars();
                for (std::size_t i = 0; i < c.size(); ++i) {
                    const std::string le =
                        (i < b.size()) ? std::to_string(b[i]) : std::string("+Inf");
                    oss << name << "_bucket" << format_labels_with_le(pair.first, le) << ' ' << c[i];
                    if (ex[i].has_value()) {
                        oss << " # {trace_id=\"" << ex[i]->trace_id << "\"} " << ex[i]->value << ' '
                            << ex[i]->timestamp_ms;
                    }
                    oss << '\n';
                }
                oss << name << "_sum";
                if (!pair.first.empty()) oss << format_labels_with_le(pair.first, "");
                oss << ' ' << h.sum() << '\n';
                oss << name << "_count";
                if (!pair.first.empty()) oss << format_labels_with_le(pair.first, "");
                oss << ' ' << h.count() << '\n';
            }
        }
    }
    return oss.str();
}

std::size_t MetricsRegistry::series_count(const std::string& name) const {
    auto it = families_.find(name);
    if (it == families_.end()) return 0;
    if (it->second.type == MetricType::Counter) return it->second.counters.size();
    if (it->second.type == MetricType::Gauge) return it->second.gauges.size();
    return it->second.histograms.size();
}

std::uint64_t MetricsRegistry::cardinality_overflows() const { return cardinality_overflows_; }

RedMetrics::RedMetrics(MetricsRegistry& reg, std::string service,
                       std::vector<double> latency_buckets)
    : reg_(reg), service_(std::move(service)), buckets_(std::move(latency_buckets)) {}

void RedMetrics::record_request(const std::string& route, bool error, double latency_ms,
                                std::optional<Exemplar> ex) {
    const Labels labels{{"service", service_}, {"route", route}};
    reg_.counter("http_requests_total", "Total HTTP requests", labels).inc();
    if (error) {
        reg_.counter("http_errors_total", "Total HTTP errors", labels).inc();
    }
    reg_.histogram("http_request_duration_ms", "Request latency ms", buckets_, labels)
        .observe(latency_ms, std::move(ex));
}

}  // namespace archdesign
