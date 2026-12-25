// cron_expr.hpp
//
// 跨平台纯整数日历转换（Hinnant civil date 算法）与 5 字段 Cron 表达式解析器。

#pragma once

#include <bitset>
#include <optional>
#include <string>
#include <vector>

#include "common.hpp"

namespace archdesign {

DateTime to_date_time(EpochMin epoch_min);
EpochMin to_epoch_min(int year, int month, int day, int hour, int minute);

class CronExpr {
public:
    static std::optional<CronExpr> parse(const std::string& expr);

    bool matches(EpochMin epoch_min) const;
    std::optional<EpochMin> next_fire_after(EpochMin from_excl_min) const;
    std::vector<EpochMin> fire_times_between(EpochMin from_excl_min, EpochMin to_incl_min,
                                             std::size_t max_count = 1000) const;

private:
    std::bitset<60> minutes_;
    std::bitset<24> hours_;
    std::bitset<32> days_of_month_;
    std::bitset<13> months_;
    std::bitset<7> days_of_week_;
};

}  // namespace archdesign
