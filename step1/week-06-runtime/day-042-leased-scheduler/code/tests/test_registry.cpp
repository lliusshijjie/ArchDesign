#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"submit_and_complete_basic", test_submit_and_complete_basic},
        {"idempotent_submission_dedup", test_idempotent_submission_dedup},
        {"priority_and_capability_dispatch", test_priority_and_capability_dispatch},
        {"worker_capacity_limit", test_worker_capacity_limit},
        {"lease_heartbeat_prevents_reclaim", test_lease_heartbeat_prevents_reclaim},
        {"worker_crash_lease_expiry_reclaims", test_worker_crash_lease_expiry_reclaims},
        {"zombie_gc_pause_blocked_by_fencing", test_zombie_gc_pause_blocked_by_fencing},
        {"retry_with_exponential_backoff", test_retry_with_exponential_backoff},
        {"max_attempts_moves_to_dead_letter", test_max_attempts_moves_to_dead_letter},
        {"non_retryable_fails_immediately", test_non_retryable_fails_immediately},
        {"cancel_pending_and_leased", test_cancel_pending_and_leased},
        {"periodic_job_rearms_idempotently", test_periodic_job_rearms_idempotently},
        {"coordinator_crash_and_recover", test_coordinator_crash_and_recover},
        {"end_to_end_chaos", test_end_to_end_chaos},
    };
    return cases;
}

}  // namespace archdesign::test
