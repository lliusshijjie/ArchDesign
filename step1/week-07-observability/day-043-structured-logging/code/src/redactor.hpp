// redactor.hpp
//
// PII 脱敏与长字段截断：敏感键黑名单、邮箱/手机号/银行卡/Bearer token 掩码。

#pragma once

#include <cstdint>
#include <string>

#include "common.hpp"

namespace archdesign {

class Redactor {
public:
    explicit Redactor(std::size_t max_value_len = 256);

    bool is_sensitive_key(const std::string& key) const;
    std::string scrub_text(const std::string& text, std::uint64_t& redactions) const;
    std::uint64_t redact_event(LogEvent& event) const;

private:
    std::size_t max_value_len_;
};

}  // namespace archdesign
