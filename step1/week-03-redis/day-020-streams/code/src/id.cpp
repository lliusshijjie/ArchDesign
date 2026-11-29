#include "id.hpp"

#include <charconv>
#include <stdexcept>

namespace archdesign {

bool operator<(const Id& a, const Id& b) {
    return a.ms < b.ms || (a.ms == b.ms && a.seq < b.seq);
}

bool operator==(const Id& a, const Id& b) { return a.ms == b.ms && a.seq == b.seq; }

bool operator!=(const Id& a, const Id& b) { return !(a == b); }

bool operator<=(const Id& a, const Id& b) { return a < b || a == b; }

std::string id_to_string(const Id& id) {
    return std::to_string(id.ms) + "-" + std::to_string(id.seq);
}

std::optional<Id> parse_id(std::string_view text) {
    const std::size_t dash = text.find('-');
    if (dash == std::string_view::npos || dash == 0 || dash + 1 >= text.size()) return std::nullopt;

    auto parse_u64 = [](std::string_view part) -> std::optional<std::uint64_t> {
        std::uint64_t value = 0;
        auto [ptr, ec] = std::from_chars(part.data(), part.data() + part.size(), value);
        if (ec != std::errc{} || ptr != part.data() + part.size()) return std::nullopt;
        return value;
    };

    const auto ms = parse_u64(text.substr(0, dash));
    const auto seq = parse_u64(text.substr(dash + 1));
    if (!ms || !seq) return std::nullopt;
    return Id{*ms, *seq};
}

Id next_id(const Id& id) {
    if (id.seq == UINT64_MAX) return Id{id.ms + 1, 0};
    return Id{id.ms, id.seq + 1};
}

}  // namespace archdesign
