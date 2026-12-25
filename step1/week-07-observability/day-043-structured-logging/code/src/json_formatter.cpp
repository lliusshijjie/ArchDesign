#include "json_formatter.hpp"

#include <cstdio>
#include <sstream>

namespace archdesign {

std::string escape_json_string(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 8);
    for (unsigned char c : input) {
        switch (c) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            case '\b':
                out += "\\b";
                break;
            case '\f':
                out += "\\f";
                break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

namespace {

void append_value(std::ostringstream& oss, const FieldValue& v) {
    if (const auto* s = std::get_if<std::string>(&v)) {
        oss << '"' << escape_json_string(*s) << '"';
    } else if (const auto* i = std::get_if<std::int64_t>(&v)) {
        oss << *i;
    } else if (const auto* d = std::get_if<double>(&v)) {
        oss << *d;
    } else if (const auto* b = std::get_if<bool>(&v)) {
        oss << (*b ? "true" : "false");
    }
}

}  // namespace

std::string format_json_line(const LogEvent& event) {
    std::ostringstream oss;
    oss << "{\"ts\":" << event.timestamp_ms << ",\"level\":\"" << level_to_string(event.level)
        << "\",\"logger\":\"" << escape_json_string(event.logger) << "\",\"msg\":\""
        << escape_json_string(event.message) << "\"";
    if (!event.trace_id.empty()) {
        oss << ",\"trace_id\":\"" << escape_json_string(event.trace_id) << "\"";
    }
    if (!event.span_id.empty()) {
        oss << ",\"span_id\":\"" << escape_json_string(event.span_id) << "\"";
    }
    for (const Field& f : event.fields) {
        oss << ",\"" << escape_json_string(f.key) << "\":";
        append_value(oss, f.value);
    }
    oss << '}';
    return oss.str();
}

}  // namespace archdesign
