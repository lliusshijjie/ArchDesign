#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"initial_follower", test_initial_follower},
        {"single_node_leader", test_single_node_leader},
        {"majority_election", test_majority_election},
        {"vote_rejects_stale", test_vote_rejects_stale},
        {"log_up_to_date", test_log_up_to_date},
        {"heartbeat", test_heartbeat},
        {"replicate", test_replicate},
        {"commit", test_commit},
        {"log_conflict", test_log_conflict},
        {"term_fencing", test_term_fencing},
        {"partition_minority", test_partition_minority},
        {"partition_majority", test_partition_majority},
        {"catch_up", test_catch_up},
        {"end_to_end", test_end_to_end},
    };
    return cases;
}

}  // namespace archdesign::test
