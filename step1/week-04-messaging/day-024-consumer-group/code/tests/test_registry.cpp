#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"range_assignment", test_range_assignment},
        {"round_robin", test_round_robin},
        {"cooperative", test_cooperative},
        {"cooperative_revoked", test_cooperative_revoked},
        {"join", test_join},
        {"sync", test_sync},
        {"rebalance_add", test_rebalance_add},
        {"leave", test_leave},
        {"commit_fetch", test_commit_fetch},
        {"generation_fence", test_generation_fence},
        {"unknown_member", test_unknown_member},
        {"reset_policy", test_reset_policy},
        {"heartbeat_expire", test_heartbeat_expire},
        {"validate", test_validate},
    };
    return cases;
}

}  // namespace archdesign::test
