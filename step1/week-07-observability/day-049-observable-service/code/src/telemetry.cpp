#include "telemetry.hpp"

#include <cctype>
#include <cstdio>
#include <sstream>

namespace archdesign {

namespace {

bool is_lower_hex(const std::string& s) {
    for (char c : s) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

bool is_all_zero(const std::string& s) {
    for (char c : s) {
        if (c != '0') return false;
    }
    return true;
}

const double kBounds[4] = {10.0, 50.0, 100.0, 500.0};

}  // namespace

TelemetryHub::TelemetryHub(std::string service_name, Ms slow_threshold_ms, bool keep_logs,
                           std::uint64_t seed)
    : service_name_(std::move(service_name)),
      slow_threshold_ms_(slow_threshold_ms),
      keep_logs_(keep_logs),
      rng_(seed) {}

std::string TelemetryHub::next_hex64() {
    std::uint64_t v = rng_();
    if (v == 0) v = 1;
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(v));
    return std::string(buf);
}

std::pair<std::string, std::string> TelemetryHub::extract_or_start_trace(
    const Headers& headers, std::string& parent_span_id) {
    parent_span_id.clear();
    auto it = headers.find("traceparent");
    if (it != headers.end() && it->second.size() == 55 && it->second[2] == '-' &&
        it->second[35] == '-' && it->second[52] == '-') {
        const std::string ver = it->second.substr(0, 2);
        const std::string tid = it->second.substr(3, 32);
        const std::string sid = it->second.substr(36, 16);
        if (ver == "00" && is_lower_hex(tid) && !is_all_zero(tid) && is_lower_hex(sid) &&
            !is_all_zero(sid)) {
            parent_span_id = sid;
            return {tid, next_hex64()};
        }
    }
    return {next_hex64() + next_hex64(), next_hex64()};
}

std::string TelemetryHub::escape_json(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 4);
    for (unsigned char c : text) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else out.push_back(static_cast<char>(c));
    }
    return out;
}

std::string TelemetryHub::scrub_pii(const std::string& text) {
    std::string out = text;
    // 掩码 Bearer token 与 password=...
    for (const std::string prefix : {"Bearer ", "password=", "token="}) {
        std::size_t pos = 0;
        while ((pos = out.find(prefix, pos)) != std::string::npos) {
            const std::size_t start = pos + prefix.size();
            std::size_t end = start;
            while (end < out.size() && !std::isspace(static_cast<unsigned char>(out[end])) &&
                   out[end] != '&' && out[end] != ',') {
                ++end;
            }
            if (end > start && out.compare(start, end - start, "[REDACTED]") != 0) {
                out.replace(start, end - start, "[REDACTED]");
                pos = start + 10;
            } else {
                pos = end;
            }
        }
    }
    return out;
}

void TelemetryHub::record_request(const std::string& route_label, int status, Ms latency_ms,
                                  Ms now_ms, const std::string& trace_id,
                                  const std::string& span_id, const std::string& parent_span_id,
                                  const std::string& message) {
    ++total_requests_;
    const bool is_err = status >= 500;
    if (is_err) ++total_errors_;

    RouteStats& rs = routes_[route_label];
    if (rs.buckets.empty()) rs.buckets.assign(5, 0);
    ++rs.requests;
    if (is_err) ++rs.errors;
    rs.sum_ms += static_cast<double>(latency_ms);
    for (std::size_t i = 0; i < 4; ++i) {
        if (static_cast<double>(latency_ms) <= kBounds[i]) ++rs.buckets[i];
    }
    ++rs.buckets[4];
    if (is_err || latency_ms >= slow_threshold_ms_) {
        rs.last_exemplar_trace = trace_id;
        kept_traces_.push_back(SpanRecord{trace_id, span_id, parent_span_id, route_label, status,
                                          latency_ms});
    } else {
        ++dropped_traces_;
    }

    if (keep_logs_) {
        std::ostringstream oss;
        oss << "{\"ts\":" << now_ms << ",\"svc\":\"" << escape_json(service_name_)
            << "\",\"route\":\"" << escape_json(route_label) << "\",\"status\":" << status
            << ",\"latency_ms\":" << latency_ms << ",\"trace_id\":\"" << trace_id
            << "\",\"span_id\":\"" << span_id << "\",\"msg\":\""
            << escape_json(scrub_pii(message)) << "\"}";
        logs_.push_back(oss.str());
    }
}

std::string TelemetryHub::scrape_prometheus() const {
    std::ostringstream oss;
    oss << "# TYPE http_requests_total counter\n";
    for (const auto& [route, rs] : routes_) {
        oss << "http_requests_total{service=\"" << service_name_ << "\",route=\"" << route << "\"} "
            << rs.requests << '\n';
    }
    oss << "# TYPE http_errors_total counter\n";
    for (const auto& [route, rs] : routes_) {
        oss << "http_errors_total{service=\"" << service_name_ << "\",route=\"" << route << "\"} "
            << rs.errors << '\n';
    }
    oss << "# TYPE http_request_duration_ms histogram\n";
    for (const auto& [route, rs] : routes_) {
        if (rs.buckets.empty()) continue;
        for (std::size_t i = 0; i < 4; ++i) {
            oss << "http_request_duration_ms_bucket{route=\"" << route << "\",le=\""
                << static_cast<int>(kBounds[i]) << "\"} " << rs.buckets[i] << '\n';
        }
        oss << "http_request_duration_ms_bucket{route=\"" << route << "\",le=\"+Inf\"} "
            << rs.buckets[4];
        if (!rs.last_exemplar_trace.empty()) {
            oss << " # {trace_id=\"" << rs.last_exemplar_trace << "\"}";
        }
        oss << '\n';
        oss << "http_request_duration_ms_sum{route=\"" << route << "\"} " << rs.sum_ms << '\n';
        oss << "http_request_duration_ms_count{route=\"" << route << "\"} " << rs.requests << '\n';
    }
    return oss.str();
}

const std::vector<std::string>& TelemetryHub::logs() const { return logs_; }
const std::vector<SpanRecord>& TelemetryHub::kept_traces() const { return kept_traces_; }
std::uint64_t TelemetryHub::dropped_traces() const { return dropped_traces_; }
std::uint64_t TelemetryHub::total_requests() const { return total_requests_; }
std::uint64_t TelemetryHub::total_errors() const { return total_errors_; }

}  // namespace archdesign
