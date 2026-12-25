#include "w3c_context.hpp"

#include <cctype>
#include <cstdio>
#include <sstream>

namespace archdesign {

namespace {

bool is_lower_hex(const std::string& s) {
    for (char c : s) {
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!ok) return false;
    }
    return true;
}

bool is_all_zero(const std::string& s) {
    for (char c : s) {
        if (c != '0') return false;
    }
    return true;
}

std::string to_lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

}  // namespace

std::optional<SpanContext> parse_traceparent(const std::string& header) {
    // 严格格式：00-<32 lower hex>-<16 lower hex>-<2 lower hex> (长度 55)
    if (header.size() != 55) return std::nullopt;
    if (header[2] != '-' || header[35] != '-' || header[52] != '-') return std::nullopt;

    const std::string version = header.substr(0, 2);
    const std::string trace_id = header.substr(3, 32);
    const std::string span_id = header.substr(36, 16);
    const std::string flags_str = header.substr(53, 2);

    if (!is_lower_hex(version) || version == "ff" || version != "00") return std::nullopt;
    if (!is_lower_hex(trace_id) || is_all_zero(trace_id)) return std::nullopt;
    if (!is_lower_hex(span_id) || is_all_zero(span_id)) return std::nullopt;
    if (!is_lower_hex(flags_str)) return std::nullopt;

    unsigned int flags = 0;
    std::sscanf(flags_str.c_str(), "%02x", &flags);
    return SpanContext{trace_id, span_id, static_cast<std::uint8_t>(flags)};
}

std::string format_traceparent(const SpanContext& ctx) {
    char buf[4];
    std::snprintf(buf, sizeof(buf), "%02x", static_cast<unsigned>(ctx.trace_flags));
    return "00-" + ctx.trace_id + "-" + ctx.span_id + "-" + buf;
}

std::optional<SpanContext> extract_context(const Headers& headers) {
    for (const auto& [k, v] : headers) {
        if (to_lower(k) == "traceparent") {
            return parse_traceparent(v);
        }
    }
    return std::nullopt;
}

void inject_context(Headers& headers, const SpanContext& ctx) {
    headers["traceparent"] = format_traceparent(ctx);
}

std::map<std::string, std::string> extract_baggage(const Headers& headers) {
    std::map<std::string, std::string> out;
    for (const auto& [k, v] : headers) {
        if (to_lower(k) != "baggage") continue;
        std::istringstream iss(v);
        std::string item;
        while (std::getline(iss, item, ',')) {
            const std::size_t eq = item.find('=');
            if (eq == std::string::npos || eq == 0) continue;
            out[item.substr(0, eq)] = item.substr(eq + 1);
        }
    }
    return out;
}

void inject_baggage(Headers& headers, const std::map<std::string, std::string>& baggage) {
    if (baggage.empty()) return;
    std::string val;
    bool first = true;
    for (const auto& [k, v] : baggage) {
        if (!first) val.push_back(',');
        first = false;
        val += k;
        val.push_back('=');
        val += v;
    }
    headers["baggage"] = std::move(val);
}

}  // namespace archdesign
