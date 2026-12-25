#include "cron_expr.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace archdesign {

namespace {

// Hinnant days_from_civil: 公元纪年日期 -> 1970-01-01 起的天数。
std::int64_t days_from_civil(int y, int m, int d) {
    y -= (m <= 2) ? 1 : 0;
    const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + static_cast<unsigned>(d) - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

void civil_from_days(std::int64_t z, int& year, int& month, int& day) {
    z += 719468;
    const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    std::int64_t y = static_cast<std::int64_t>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp + (mp < 10 ? 3 : -9);
    y += (m <= 2) ? 1 : 0;
    year = static_cast<int>(y);
    month = static_cast<int>(m);
    day = static_cast<int>(d);
}

bool parse_int(const std::string& s, int& out) {
    if (s.empty()) return false;
    for (unsigned char c : s) {
        if (!std::isdigit(c)) return false;
    }
    try {
        out = std::stoi(s);
    } catch (...) {
        return false;
    }
    return true;
}

template <std::size_t N>
bool parse_field(const std::string& token, int min_val, int max_val, bool map_7_to_0,
                 std::bitset<N>& bits) {
    if (token.empty()) return false;
    std::istringstream iss(token);
    std::string part;
    while (std::getline(iss, part, ',')) {
        if (part.empty()) return false;
        int step = 1;
        std::string range = part;
        const std::size_t slash = part.find('/');
        if (slash != std::string::npos) {
            range = part.substr(0, slash);
            if (!parse_int(part.substr(slash + 1), step) || step <= 0) return false;
        }

        int start = min_val;
        int end = max_val;
        if (range == "*") {
            start = min_val;
            end = max_val;
        } else {
            const std::size_t dash = range.find('-');
            if (dash != std::string::npos) {
                if (!parse_int(range.substr(0, dash), start) ||
                    !parse_int(range.substr(dash + 1), end)) {
                    return false;
                }
            } else {
                if (!parse_int(range, start)) return false;
                end = (slash != std::string::npos) ? max_val : start;
            }
        }

        if (map_7_to_0) {
            if (start == 7) start = 0;
            if (end == 7 && range.find('-') == std::string::npos) end = 0;
        }
        const int upper_limit = map_7_to_0 ? 7 : max_val;
        if (start < min_val || end > upper_limit || start > end) return false;

        for (int v = start; v <= end; v += step) {
            const int mapped = (map_7_to_0 && v == 7) ? 0 : v;
            if (mapped < 0 || static_cast<std::size_t>(mapped) >= N) return false;
            bits.set(static_cast<std::size_t>(mapped));
        }
    }
    return bits.any();
}

}  // namespace

DateTime to_date_time(EpochMin epoch_min) {
    constexpr std::int64_t kMinsPerDay = 1440;
    std::int64_t days = epoch_min / kMinsPerDay;
    std::int64_t rem = epoch_min % kMinsPerDay;
    if (rem < 0) {
        rem += kMinsPerDay;
        --days;
    }
    DateTime dt;
    civil_from_days(days, dt.year, dt.month, dt.day);
    dt.hour = static_cast<int>(rem / 60);
    dt.minute = static_cast<int>(rem % 60);
    int dow = static_cast<int>((days + 4) % 7);
    if (dow < 0) dow += 7;
    dt.dow = dow;
    return dt;
}

EpochMin to_epoch_min(int year, int month, int day, int hour, int minute) {
    return days_from_civil(year, month, day) * 1440 + static_cast<std::int64_t>(hour) * 60 +
           static_cast<std::int64_t>(minute);
}

std::optional<CronExpr> CronExpr::parse(const std::string& expr) {
    std::istringstream iss(expr);
    std::vector<std::string> fields;
    std::string f;
    while (iss >> f) fields.push_back(f);
    if (fields.size() != 5) return std::nullopt;

    CronExpr out;
    if (!parse_field(fields[0], 0, 59, false, out.minutes_)) return std::nullopt;
    if (!parse_field(fields[1], 0, 23, false, out.hours_)) return std::nullopt;
    if (!parse_field(fields[2], 1, 31, false, out.days_of_month_)) return std::nullopt;
    if (!parse_field(fields[3], 1, 12, false, out.months_)) return std::nullopt;
    if (!parse_field(fields[4], 0, 6, true, out.days_of_week_)) return std::nullopt;
    return out;
}

bool CronExpr::matches(EpochMin epoch_min) const {
    const DateTime dt = to_date_time(epoch_min);
    return minutes_.test(static_cast<std::size_t>(dt.minute)) &&
           hours_.test(static_cast<std::size_t>(dt.hour)) &&
           days_of_month_.test(static_cast<std::size_t>(dt.day)) &&
           months_.test(static_cast<std::size_t>(dt.month)) &&
           days_of_week_.test(static_cast<std::size_t>(dt.dow));
}

std::optional<EpochMin> CronExpr::next_fire_after(EpochMin from_excl_min) const {
    // 上界 4 年（覆盖闰年），防止不存在的日期（如 2 月 30 日）死循环。
    constexpr EpochMin kMaxHorizon = 4 * 366 * 1440;
    const EpochMin limit = from_excl_min + kMaxHorizon;
    for (EpochMin t = from_excl_min + 1; t <= limit; ++t) {
        if (matches(t)) return t;
    }
    return std::nullopt;
}

std::vector<EpochMin> CronExpr::fire_times_between(EpochMin from_excl_min, EpochMin to_incl_min,
                                                   std::size_t max_count) const {
    std::vector<EpochMin> out;
    for (EpochMin t = from_excl_min + 1; t <= to_incl_min && out.size() < max_count; ++t) {
        if (matches(t)) out.push_back(t);
    }
    return out;
}

}  // namespace archdesign
