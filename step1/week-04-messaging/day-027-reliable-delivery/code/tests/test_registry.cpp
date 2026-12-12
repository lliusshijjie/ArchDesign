#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"outbox_atomic", test_outbox_atomic},
        {"outbox_publish", test_outbox_publish},
        {"outbox_crash_duplicate", test_outbox_crash_duplicate},
        {"consumer_apply", test_consumer_apply},
        {"consumer_duplicate", test_consumer_duplicate},
        {"consumer_ack", test_consumer_ack},
        {"transient_retry", test_transient_retry},
        {"poison_dlq", test_poison_dlq},
        {"crash_after_apply", test_crash_after_apply},
        {"ordering", test_ordering},
        {"inbox_window", test_inbox_window},
        {"metrics", test_metrics},
        {"multi_order", test_multi_order},
        {"missing_order_dlq", test_missing_order_dlq},
    };
    return cases;
}

}  // namespace archdesign::test
