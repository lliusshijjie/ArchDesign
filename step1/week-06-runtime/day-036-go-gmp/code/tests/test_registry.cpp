#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"spawn_and_run_basic", test_spawn_and_run_basic},
        {"runnext_lifo_locality", test_runnext_lifo_locality},
        {"local_queue_overflow_to_global", test_local_queue_overflow_to_global},
        {"global_queue_fairness_61", test_global_queue_fairness_61},
        {"work_stealing_balances_load", test_work_stealing_balances_load},
        {"spinning_m_cap", test_spinning_m_cap},
        {"sysmon_preempts_cpu_hog", test_sysmon_preempts_cpu_hog},
        {"preempted_g_resumes_and_finishes", test_preempted_g_resumes_and_finishes},
        {"syscall_handoffp_keeps_p_busy", test_syscall_handoffp_keeps_p_busy},
        {"syscall_return_requeues_g", test_syscall_return_requeues_g},
        {"netpoller_nonblocking_io", test_netpoller_nonblocking_io},
        {"m_count_grows_on_blocking_syscalls", test_m_count_grows_on_blocking_syscalls},
        {"metrics_track_steals_and_preemptions", test_metrics_track_steals_and_preemptions},
        {"end_to_end", test_end_to_end},
    };
    return cases;
}

}  // namespace archdesign::test
