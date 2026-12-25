#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"probes_starting_to_running", test_probes_starting_to_running},
        {"sigterm_flips_readiness_keeps_liveness", test_sigterm_flips_readiness_keeps_liveness},
        {"prestop_accepts_stale_routed_traffic", test_prestop_accepts_stale_routed_traffic},
        {"draining_rejects_new_connections", test_draining_rejects_new_connections},
        {"idle_keepalive_closed_immediately", test_idle_keepalive_closed_immediately},
        {"active_keepalive_closes_after_response", test_active_keepalive_closes_after_response},
        {"fast_exit_when_drained_early", test_fast_exit_when_drained_early},
        {"deadline_cancels_stragglers", test_deadline_cancels_stragglers},
        {"cleanup_hooks_run_lifo", test_cleanup_hooks_run_lifo},
        {"cleanup_hook_failure_continues", test_cleanup_hook_failure_continues},
        {"idempotent_repeated_sigterm", test_idempotent_repeated_sigterm},
        {"prestop_zero_skips_directly_to_draining", test_prestop_zero_skips_directly_to_draining},
        {"metrics_track_drained_and_aborted", test_metrics_track_drained_and_aborted},
        {"end_to_end", test_end_to_end},
    };
    return cases;
}

}  // namespace archdesign::test
