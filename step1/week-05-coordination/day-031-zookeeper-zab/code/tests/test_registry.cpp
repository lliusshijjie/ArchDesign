#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"zxid_encoding", test_zxid_encoding},
        {"zab_leader_election", test_zab_leader_election},
        {"zab_atomic_broadcast", test_zab_atomic_broadcast},
        {"zab_epoch_fencing", test_zab_epoch_fencing},
        {"zab_recovery_trunc_diff", test_zab_recovery_trunc_diff},
        {"znode_crud_and_cas", test_znode_crud_and_cas},
        {"sequential_nodes", test_sequential_nodes},
        {"ephemeral_no_children", test_ephemeral_no_children},
        {"session_heartbeat_and_expire", test_session_heartbeat_and_expire},
        {"watch_data_one_shot", test_watch_data_one_shot},
        {"watch_exists_create_delete", test_watch_exists_create_delete},
        {"watch_children_changed", test_watch_children_changed},
        {"leader_election_recipe", test_leader_election_recipe},
        {"end_to_end", test_end_to_end},
    };
    return cases;
}

}  // namespace archdesign::test
