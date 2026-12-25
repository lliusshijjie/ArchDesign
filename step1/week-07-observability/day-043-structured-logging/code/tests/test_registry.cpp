#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"json_basic_types", test_json_basic_types},
        {"json_escapes_log_injection", test_json_escapes_log_injection},
        {"level_filtering", test_level_filtering},
        {"context_raii_scope_and_override", test_context_raii_scope_and_override},
        {"context_snapshot_async_propagation", test_context_snapshot_async_propagation},
        {"redactor_sensitive_keys", test_redactor_sensitive_keys},
        {"redactor_email_and_phone_patterns", test_redactor_email_and_phone_patterns},
        {"redactor_card_and_truncation", test_redactor_card_and_truncation},
        {"sampler_burst_and_thereafter", test_sampler_burst_and_thereafter},
        {"sampler_window_reset", test_sampler_window_reset},
        {"sampler_per_key_isolation", test_sampler_per_key_isolation},
        {"sampler_never_drops_errors", test_sampler_never_drops_errors},
        {"metrics_accuracy", test_metrics_accuracy},
        {"end_to_end", test_end_to_end},
    };
    return cases;
}

}  // namespace archdesign::test
