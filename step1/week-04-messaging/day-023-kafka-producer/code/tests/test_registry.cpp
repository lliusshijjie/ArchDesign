#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"batch_accumulate", test_batch_accumulate},
        {"linger", test_linger},
        {"flush", test_flush},
        {"partitions", test_partitions},
        {"acks", test_acks},
        {"retry_success", test_retry_success},
        {"retry_exhausted", test_retry_exhausted},
        {"idempotent_duplicate", test_idempotent_duplicate},
        {"non_idempotent_duplicate", test_non_idempotent_duplicate},
        {"out_of_order", test_out_of_order},
        {"buffer_full", test_buffer_full},
        {"batch_full_ready", test_batch_full_ready},
        {"order_preserved", test_order_preserved},
        {"partition_for", test_partition_for},
    };
    return cases;
}

}  // namespace archdesign::test
