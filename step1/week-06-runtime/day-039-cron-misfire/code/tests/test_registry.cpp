#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"cron_parse_star_and_step", test_cron_parse_star_and_step},
        {"cron_parse_range_and_list", test_cron_parse_range_and_list},
        {"cron_parse_invalid_rejected", test_cron_parse_invalid_rejected},
        {"calendar_leap_year_and_month_end", test_calendar_leap_year_and_month_end},
        {"misfire_fire_all_catchup", test_misfire_fire_all_catchup},
        {"misfire_fire_once_coalesce", test_misfire_fire_once_coalesce},
        {"misfire_do_nothing_skip", test_misfire_do_nothing_skip},
        {"starting_deadline_drops_stale", test_starting_deadline_drops_stale},
        {"concurrency_allow", test_concurrency_allow},
        {"concurrency_forbid", test_concurrency_forbid},
        {"concurrency_replace", test_concurrency_replace},
        {"distributed_dedup_two_schedulers", test_distributed_dedup_two_schedulers},
        {"lease_expiry_takeover_and_fencing", test_lease_expiry_takeover_and_fencing},
        {"end_to_end", test_end_to_end},
    };
    return cases;
}

}  // namespace archdesign::test
