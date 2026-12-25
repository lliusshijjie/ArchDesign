#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"redis_set_nx_px_mutual_exclusion", test_redis_set_nx_px_mutual_exclusion},
        {"redis_unsafe_unlock_deletes_other_owner", test_redis_unsafe_unlock_deletes_other_owner},
        {"redis_safe_owner_checked_unlock", test_redis_safe_owner_checked_unlock},
        {"redis_watchdog_renewal", test_redis_watchdog_renewal},
        {"redlock_quorum_acquire_and_release", test_redlock_quorum_acquire_and_release},
        {"redlock_validity_window_expired", test_redlock_validity_window_expired},
        {"redlock_clock_jump_breaks_safety", test_redlock_clock_jump_breaks_safety},
        {"gc_pause_corrupts_unfenced_storage", test_gc_pause_corrupts_unfenced_storage},
        {"etcd_lease_and_keepalive", test_etcd_lease_and_keepalive},
        {"etcd_txn_monotonic_fencing_token", test_etcd_txn_monotonic_fencing_token},
        {"etcd_lease_revoke_releases_lock", test_etcd_lease_revoke_releases_lock},
        {"fenced_storage_blocks_stale_gc_pause", test_fenced_storage_blocks_stale_gc_pause},
        {"fenced_storage_allows_same_owner_multiple_writes", test_fenced_storage_allows_same_owner_multiple_writes},
        {"end_to_end", test_end_to_end},
    };
    return cases;
}

}  // namespace archdesign::test
