// tests_dist_lock.cpp
//
// 验证 Redis 锁、unsafe unlock 反例、Redlock 延迟与时钟跳变漏洞、etcd 租约与 fencing token。

#include "test_support.hpp"

namespace archdesign::test {

void test_redis_set_nx_px_mutual_exclusion() {
    RedisLockService r;
    check(r.set_nx_px("k", "a", 100, 0), "a acquires");
    check(!r.set_nx_px("k", "b", 100, 50), "b blocked while locked");
    check(r.set_nx_px("k", "b", 100, 100), "b acquires after ttl expiry");
}

void test_redis_unsafe_unlock_deletes_other_owner() {
    RedisLockService r;
    check(r.set_nx_px("k", "a", 100, 0), "a acquires");
    check(r.set_nx_px("k", "b", 100, 120), "a expired, b acquires");
    r.unlock_unsafe("k");  // 反例：a 迟到无条件 DEL 删掉了 b 的锁！
    check(!r.owner_of("k", 121).has_value(), "unsafe unlock erroneously deleted b's lock");
}

void test_redis_safe_owner_checked_unlock() {
    RedisLockService r;
    check(r.set_nx_px("k", "a", 100, 0), "a acquires");
    check(r.set_nx_px("k", "b", 100, 120), "b acquires");
    check(!r.unlock_safe("k", "a", 121), "a rejected");
    check(r.owner_of("k", 121) == "b", "b still owns lock");
    check(r.unlock_safe("k", "b", 122), "b unlocks safely");
}

void test_redis_watchdog_renewal() {
    RedisLockService r;
    check(r.set_nx_px("k", "a", 100, 0), "a acquires");
    check(r.renew("k", "a", 100, 80), "watchdog renews to 180");
    check(!r.set_nx_px("k", "b", 100, 150), "still owned by a");
    check(r.set_nx_px("k", "b", 100, 180), "expires at 180");
}

void test_redlock_quorum_acquire_and_release() {
    RedlockCluster rl(5);
    rl.set_node_down(3, true);
    rl.set_node_down(4, true);
    const LockResult res = rl.acquire("job", "a", 1000, 0);
    check(res.acquired && res.validity_ms > 0, "acquired with 3/5 quorum");
    check(!rl.acquire("job", "b", 1000, 10).acquired, "b blocked");
    rl.release("job", "a", 20);
    check(rl.acquire("job", "b", 1000, 30).acquired, "b acquires after release");
}

void test_redlock_validity_window_expired() {
    RedlockCluster rl(5);
    for (int i = 0; i < 5; ++i) rl.set_node_latency(i, 30);  // 总延迟 150ms > ttl 100ms
    const LockResult res = rl.acquire("job", "a", 100, 0);
    check(!res.acquired, "failed because elapsed > ttl");
    check(rl.active_holders("job", 0).empty(), "rolled back partial locks");
}

void test_redlock_clock_jump_breaks_safety() {
    RedlockCluster rl(5);
    const LockResult a = rl.acquire("res", "A", 1000, 0);
    check(a.acquired, "A acquired lock on all 5 nodes");

    // 3 个节点的系统时钟突然向前跳变 2000ms，导致锁在多数派上提前过期！
    rl.jump_clock(0, 2000);
    rl.jump_clock(1, 2000);
    rl.jump_clock(2, 2000);

    const LockResult b = rl.acquire("res", "B", 1000, 10);
    check(b.acquired, "B ALSO acquired lock while A believes its lease is still valid!");
}

void test_gc_pause_corrupts_unfenced_storage() {
    EtcdLockService etcd;
    FencedStorage storage;
    const LeaseId l1 = etcd.grant_lease(100, 0);
    const LeaseId l2 = etcd.grant_lease(100, 200);
    const LockResult a = etcd.try_lock("doc", "A", l1, 0);
    // A 发生 GC 停顿，锁过期后 B 获取锁并写入 new_data。
    const LockResult b = etcd.try_lock("doc", "B", l2, 200);
    check(a.acquired && b.acquired, "both acquired at different times");
    storage.write_unfenced("doc", "from-B");
    storage.write_unfenced("doc", "stale-from-A");  // 无 fencing，旧写覆盖新写！
    check(storage.read("doc") == "stale-from-A", "unfenced storage corrupted by zombie write");
}

void test_etcd_lease_and_keepalive() {
    EtcdLockService etcd;
    const LeaseId l1 = etcd.grant_lease(100, 0);
    check(etcd.try_lock("k", "A", l1, 0).acquired, "locked");
    check(etcd.keepalive(l1, 80), "keepalive extends to 180");
    check(etcd.holder_of("k", 150) == "A", "still held at 150");
    check(!etcd.holder_of("k", 180).has_value(), "auto-released at 180");
}

void test_etcd_txn_monotonic_fencing_token() {
    EtcdLockService etcd;
    const LeaseId l1 = etcd.grant_lease(100, 0);
    const LeaseId l2 = etcd.grant_lease(100, 0);
    const LockResult r1 = etcd.try_lock("k", "A", l1, 0);
    check(etcd.unlock("k", "A", l1, 10), "A unlocked");
    const LockResult r2 = etcd.try_lock("k", "B", l2, 20);
    check(r1.fencing_token > 0 && r2.fencing_token > r1.fencing_token,
          "fencing tokens strictly increase");
}

void test_etcd_lease_revoke_releases_lock() {
    EtcdLockService etcd;
    const LeaseId l1 = etcd.grant_lease(1000, 0);
    check(etcd.try_lock("k", "A", l1, 0).acquired, "locked");
    check(etcd.revoke_lease(l1, 10), "revoked");
    check(!etcd.holder_of("k", 11).has_value(), "lock immediately released");
}

void test_fenced_storage_blocks_stale_gc_pause() {
    EtcdLockService etcd;
    FencedStorage storage;
    const LeaseId l1 = etcd.grant_lease(100, 0);
    const LeaseId l2 = etcd.grant_lease(100, 200);
    const LockResult a = etcd.try_lock("doc", "A", l1, 0);
    const LockResult b = etcd.try_lock("doc", "B", l2, 200);

    check(storage.write_fenced("doc", "from-B", b.fencing_token) == WriteStatus::Ok, "B writes");
    check(storage.write_fenced("doc", "stale-from-A", a.fencing_token) == WriteStatus::StaleToken,
          "A's zombie write rejected");
    check(storage.read("doc") == "from-B", "data stayed intact");
    check(storage.rejected_count() == 1, "rejection counted");
}

void test_fenced_storage_allows_same_owner_multiple_writes() {
    FencedStorage storage;
    check(storage.write_fenced("doc", "v1", 5) == WriteStatus::Ok, "write 1");
    check(storage.write_fenced("doc", "v2", 5) == WriteStatus::Ok, "same token allowed");
    check(storage.read("doc") == "v2", "updated to v2");
}

void test_end_to_end() {
    EtcdLockService etcd;
    FencedStorage storage;
    const LeaseId l1 = etcd.grant_lease(50, 0);
    const LockResult a = etcd.try_lock("acct:1", "A", l1, 0);
    check(storage.write_fenced("acct:1", "100", a.fencing_token) == WriteStatus::Ok, "A initial");

    const LeaseId l2 = etcd.grant_lease(100, 60);
    const LockResult b = etcd.try_lock("acct:1", "B", l2, 60);
    check(b.fencing_token > a.fencing_token, "B higher token");
    check(storage.write_fenced("acct:1", "200", b.fencing_token) == WriteStatus::Ok, "B updates");
    check(storage.write_fenced("acct:1", "999", a.fencing_token) == WriteStatus::StaleToken,
          "A stale blocked");
    check(etcd.unlock("acct:1", "B", l2, 70), "B releases cleanly");
    check(storage.read("acct:1") == "200", "final state consistent");
}

}  // namespace archdesign::test
