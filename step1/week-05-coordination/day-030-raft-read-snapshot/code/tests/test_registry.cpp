#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"noop_on_election", test_noop_on_election},
        {"kv_apply", test_kv_apply},
        {"read_index_linearizable", test_read_index_linearizable},
        {"read_index_rejects_partitioned", test_read_index_rejects_partitioned},
        {"lease_read_fast_path", test_lease_read_fast_path},
        {"lease_read_expires", test_lease_read_expires},
        {"snapshot_compact", test_snapshot_compact},
        {"install_snapshot_lagging", test_install_snapshot_lagging},
        {"install_snapshot_stale_ignored", test_install_snapshot_stale_ignored},
        {"learner_replication", test_learner_replication},
        {"joint_consensus_quorum", test_joint_consensus_quorum},
        {"membership_expand_3_to_5", test_membership_expand_3_to_5},
        {"membership_shrink_leader_stepdown", test_membership_shrink_leader_stepdown},
        {"end_to_end", test_end_to_end},
    };
    return cases;
}

}  // namespace archdesign::test
