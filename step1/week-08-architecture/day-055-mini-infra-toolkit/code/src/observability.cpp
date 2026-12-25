// observability.cpp
//
// Day 55 InfraObservability 实现。

#include "observability.hpp"

#include <cctype>
#include <sstream>

namespace archdesign {

bool InfraObservability::is_sensitive_key(const std::string& key) {
    std::string lower;
    lower.reserve(key.size());
    for (unsigned char c : key) {
        lower.push_back(static_cast<char>(std::tolower(c)));
    }
    return lower.find("token") != std::string::npos ||
           lower.find("secret") != std::string::npos ||
           lower.find("password") != std::string::npos ||
           lower.find("authorization") != std::string::npos ||
           lower.find("api_key") != std::string::npos;
}

std::string InfraObservability::json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (char c : s) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(c);
        } else if (c == '\n') {
            out += "\\n";
        } else {
            out.push_back(c);
        }
    }
    return out;
}

void InfraObservability::set_min_level(LogLevel level) {
    std::lock_guard<std::mutex> lock(mu_);
    min_level_ = level;
}

LogLevel InfraObservability::min_level() const {
    std::lock_guard<std::mutex> lock(mu_);
    return min_level_;
}

void InfraObservability::log(LogLevel level, const std::string& msg,
                             const std::map<std::string, std::string>& fields) {
    std::lock_guard<std::mutex> lock(mu_);
    if (static_cast<int>(level) < static_cast<int>(min_level_)) {
        return;
    }
    std::ostringstream oss;
    oss << "{\"level\":\"" << log_level_name(level) << "\",\"msg\":\"" << json_escape(msg) << "\"";
    for (const auto& [k, v] : fields) {
        const std::string val = is_sensitive_key(k) ? "[REDACTED]" : json_escape(v);
        oss << ",\"" << json_escape(k) << "\":\"" << val << "\"";
    }
    oss << "}";
    logs_.push_back(oss.str());
}

std::vector<std::string> InfraObservability::logs() const {
    std::lock_guard<std::mutex> lock(mu_);
    return logs_;
}

void InfraObservability::inc_counter(const std::string& name, std::int64_t delta) {
    std::lock_guard<std::mutex> lock(mu_);
    counters_[name] += delta;
}

void InfraObservability::set_gauge(const std::string& name, double value) {
    std::lock_guard<std::mutex> lock(mu_);
    gauges_[name] = value;
}

void InfraObservability::observe_latency_ms(const std::string& name, double ms) {
    std::lock_guard<std::mutex> lock(mu_);
    auto& agg = latencies_[name];
    ++agg.count;
    agg.sum += ms;
    agg.max_val = std::max(agg.max_val, ms);
}

std::int64_t InfraObservability::counter_value(const std::string& name) const {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = counters_.find(name);
    return it == counters_.end() ? 0 : it->second;
}

double InfraObservability::gauge_value(const std::string& name) const {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = gauges_.find(name);
    return it == gauges_.end() ? 0.0 : it->second;
}

std::string InfraObservability::scrape() const {
    std::lock_guard<std::mutex> lock(mu_);
    std::ostringstream oss;
    for (const auto& [k, v] : counters_) {
        oss << "# TYPE " << k << " counter\n" << k << " " << v << "\n";
    }
    for (const auto& [k, v] : gauges_) {
        oss << "# TYPE " << k << " gauge\n" << k << " " << v << "\n";
    }
    for (const auto& [k, agg] : latencies_) {
        oss << "# TYPE " << k << " summary\n";
        oss << k << "_count " << agg.count << "\n";
        oss << k << "_sum " << agg.sum << "\n";
        oss << k << "_max " << agg.max_val << "\n";
    }
    return oss.str();
}

}  // namespace archdesign
