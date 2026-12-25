// json_formatter.hpp
//
// 安全 JSON 行格式化：转义引号、反斜杠与控制字符（防止日志注入）。

#pragma once

#include <string>

#include "common.hpp"

namespace archdesign {

std::string escape_json_string(const std::string& input);
std::string format_json_line(const LogEvent& event);

}  // namespace archdesign
