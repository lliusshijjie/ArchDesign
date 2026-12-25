// w3c_context.hpp
//
// W3C Trace Context（traceparent）解析/格式化/注入/提取与 Baggage 传播。

#pragma once

#include <map>
#include <optional>
#include <string>

#include "common.hpp"

namespace archdesign {

std::optional<SpanContext> parse_traceparent(const std::string& header);
std::string format_traceparent(const SpanContext& ctx);

std::optional<SpanContext> extract_context(const Headers& headers);
void inject_context(Headers& headers, const SpanContext& ctx);

std::map<std::string, std::string> extract_baggage(const Headers& headers);
void inject_baggage(Headers& headers, const std::map<std::string, std::string>& baggage);

}  // namespace archdesign
