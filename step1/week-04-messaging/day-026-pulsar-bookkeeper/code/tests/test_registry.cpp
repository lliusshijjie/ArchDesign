#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"bookie", test_bookie},
        {"ledger_quorum", test_ledger_quorum},
        {"ledger_failure", test_ledger_failure},
        {"ledger_failover", test_ledger_failover},
        {"managed_roll", test_managed_roll},
        {"position_read", test_position_read},
        {"publish_receive", test_publish_receive},
        {"ack", test_ack},
        {"redeliver", test_redeliver},
        {"independent_cursors", test_independent_cursors},
        {"tiered_offload", test_tiered_offload},
        {"tiered_read", test_tiered_read},
        {"read_from", test_read_from},
        {"multi_topic", test_multi_topic},
    };
    return cases;
}

}  // namespace archdesign::test
