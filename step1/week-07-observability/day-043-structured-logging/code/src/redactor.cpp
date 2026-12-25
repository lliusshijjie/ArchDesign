#include "redactor.hpp"

#include <algorithm>
#include <cctype>
#include <vector>

namespace archdesign {

namespace {

std::string to_lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool is_email_char(unsigned char c) {
    return std::isalnum(c) || c == '.' || c == '_' || c == '-' || c == '+';
}

bool is_domain_char(unsigned char c) { return std::isalnum(c) || c == '.' || c == '-'; }

bool is_word_boundary(const std::string& s, std::size_t pos) {
    if (pos >= s.size()) return true;
    return !std::isdigit(static_cast<unsigned char>(s[pos]));
}

}  // namespace

Redactor::Redactor(std::size_t max_value_len)
    : max_value_len_(std::max<std::size_t>(16, max_value_len)) {}

bool Redactor::is_sensitive_key(const std::string& key) const {
    const std::string lower = to_lower(key);
    static const std::vector<std::string> kDenylist = {
        "password", "passwd", "secret", "token", "authorization",
        "api_key",  "apikey", "ssn",    "credit_card", "card_number"};
    for (const auto& denied : kDenylist) {
        if (lower.find(denied) != std::string::npos) return true;
    }
    return false;
}

std::string Redactor::scrub_text(const std::string& text, std::uint64_t& redactions) const {
    std::string out = text;

    // 1. Bearer <token> -> Bearer [REDACTED]
    std::size_t pos = 0;
    while ((pos = out.find("Bearer ", pos)) != std::string::npos) {
        const std::size_t start = pos + 7;
        std::size_t end = start;
        while (end < out.size() && !std::isspace(static_cast<unsigned char>(out[end]))) ++end;
        if (end > start && out.compare(start, end - start, "[REDACTED]") != 0) {
            out.replace(start, end - start, "[REDACTED]");
            ++redactions;
            pos = start + 10;
        } else {
            pos = end;
        }
    }

    // 2. Email masking: alice@example.com -> a***@example.com
    std::string email_out;
    email_out.reserve(out.size());
    for (std::size_t i = 0; i < out.size();) {
        if (out[i] == '@' && !email_out.empty() &&
            is_email_char(static_cast<unsigned char>(email_out.back()))) {
            std::size_t local_start = email_out.size();
            while (local_start > 0 &&
                   is_email_char(static_cast<unsigned char>(email_out[local_start - 1]))) {
                --local_start;
            }
            std::size_t dom_end = i + 1;
            while (dom_end < out.size() && is_domain_char(static_cast<unsigned char>(out[dom_end]))) {
                ++dom_end;
            }
            const std::string domain = out.substr(i + 1, dom_end - i - 1);
            if (domain.find('.') != std::string::npos && email_out.size() > local_start) {
                const char first = email_out[local_start];
                email_out.resize(local_start);
                email_out.push_back(first);
                email_out += "***@";
                email_out += domain;
                i = dom_end;
                ++redactions;
                continue;
            }
        }
        email_out.push_back(out[i++]);
    }
    out = std::move(email_out);

    // 3. 16-digit card numbers (with optional '-' or ' ') & 11-digit phone numbers.
    std::string num_out;
    num_out.reserve(out.size());
    for (std::size_t i = 0; i < out.size();) {
        if (std::isdigit(static_cast<unsigned char>(out[i])) &&
            (i == 0 || is_word_boundary(out, i - 1))) {
            // Try 16 digits (allowing '-' separators)
            std::size_t j = i;
            std::string digits;
            while (j < out.size() && digits.size() < 17) {
                const unsigned char ch = static_cast<unsigned char>(out[j]);
                if (std::isdigit(ch)) {
                    digits.push_back(out[j]);
                } else if (ch != '-' || digits.empty()) {
                    break;
                }
                ++j;
            }
            while (j > i && out[j - 1] == '-') --j;
            if (digits.size() == 16 && is_word_boundary(out, j)) {
                num_out += "****-****-****-";
                num_out += digits.substr(12, 4);
                i = j;
                ++redactions;
                continue;
            }
            // Try 11-digit mobile number
            std::size_t k = i;
            while (k < out.size() && std::isdigit(static_cast<unsigned char>(out[k]))) ++k;
            if (k - i == 11 && is_word_boundary(out, k)) {
                num_out += out.substr(i, 3);
                num_out += "****";
                num_out += out.substr(i + 7, 4);
                i = k;
                ++redactions;
                continue;
            }
        }
        num_out.push_back(out[i++]);
    }
    out = std::move(num_out);

    if (out.size() > max_value_len_) {
        out.resize(max_value_len_);
        out += "...[truncated]";
    }
    return out;
}

std::uint64_t Redactor::redact_event(LogEvent& event) const {
    std::uint64_t count = 0;
    event.message = scrub_text(event.message, count);
    for (Field& f : event.fields) {
        if (is_sensitive_key(f.key)) {
            f.value = std::string("[REDACTED]");
            ++count;
        } else if (auto* s = std::get_if<std::string>(&f.value)) {
            *s = scrub_text(*s, count);
        }
    }
    return count;
}

}  // namespace archdesign
