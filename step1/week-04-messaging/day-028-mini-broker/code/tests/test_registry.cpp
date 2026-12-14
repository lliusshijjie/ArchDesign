#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"partition_for", test_partition_for},
        {"produce_offsets", test_produce_offsets},
        {"segment_roll", test_segment_roll},
        {"segment_index", test_segment_index},
        {"log_read", test_log_read},
        {"fetch_ack", test_fetch_ack},
        {"redeliver_unacked", test_redeliver_unacked},
        {"multiple_groups", test_multiple_groups},
        {"retention", test_retention},
        {"offset_out_of_range", test_offset_out_of_range},
        {"truncate", test_truncate},
        {"rebuild", test_rebuild},
        {"multi_topic", test_multi_topic},
        {"end_to_end", test_end_to_end},
    };
    return cases;
}

}  // namespace archdesign::test
