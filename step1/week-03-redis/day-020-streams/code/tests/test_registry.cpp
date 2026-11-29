#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"id", test_id},
        {"xadd_read", test_xadd_read},
        {"xadd_order", test_xadd_order},
        {"trim", test_trim},
        {"group_read", test_group_read},
        {"group_start_last", test_group_start_last},
        {"ack", test_ack},
        {"pending_summary", test_pending_summary},
        {"read_pending", test_read_pending},
        {"autoclaim", test_autoclaim},
        {"autoclaim_deleted", test_autoclaim_deleted},
        {"xclaim", test_xclaim},
        {"noack", test_noack},
        {"groups_info", test_groups_info},
    };
    return cases;
}

}  // namespace archdesign::test
