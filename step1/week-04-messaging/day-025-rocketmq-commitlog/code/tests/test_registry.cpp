#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"commitlog_append", test_commitlog_append},
        {"commitlog_read", test_commitlog_read},
        {"consumequeue_append", test_consumequeue_append},
        {"dispatch", test_dispatch},
        {"pull", test_pull},
        {"tag_filter", test_tag_filter},
        {"index_lookup", test_index_lookup},
        {"multi_queue", test_multi_queue},
        {"dispatch_idempotent", test_dispatch_idempotent},
        {"rebuild", test_rebuild},
        {"transaction_commit", test_transaction_commit},
        {"transaction_rollback", test_transaction_rollback},
        {"delay", test_delay},
        {"prepared_order", test_prepared_order},
    };
    return cases;
}

}  // namespace archdesign::test
