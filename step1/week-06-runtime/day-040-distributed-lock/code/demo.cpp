// demo.cpp
//
// 演示 Redlock 时钟跳变破坏互斥性，以及 etcd lease + fencing token 阻断 GC 停顿旧写。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    std::cout << "== 1. Redlock 时钟跳变反例 ==\n";
    RedlockCluster rl(5);
    const LockResult a = rl.acquire("resource", "A", 1000, 0);
    rl.jump_clock(0, 2000);
    rl.jump_clock(1, 2000);
    rl.jump_clock(2, 2000);
    const LockResult b = rl.acquire("resource", "B", 1000, 10);
    std::cout << "  A.acquired=" << a.acquired << ", B.acquired=" << b.acquired
              << " (dual lock under clock jump!)\n\n";

    std::cout << "== 2. etcd Lease + Fencing Token 保护存储 ==\n";
    EtcdLockService etcd;
    FencedStorage storage;
    const LeaseId l1 = etcd.grant_lease(100, 0);
    const LockResult ra = etcd.try_lock("order", "A", l1, 0);
    const LeaseId l2 = etcd.grant_lease(100, 150);
    const LockResult rb = etcd.try_lock("order", "B", l2, 150);
    const WriteStatus wb = storage.write_fenced("order", "from-B", rb.fencing_token);
    const WriteStatus wa = storage.write_fenced("order", "stale-from-A", ra.fencing_token);
    std::cout << "  A.token=" << ra.fencing_token << ", B.token=" << rb.fencing_token << "\n"
              << "  B write=" << (wb == WriteStatus::Ok ? "Ok" : "Stale")
              << ", A stale write=" << (wa == WriteStatus::StaleToken ? "StaleToken" : "Ok")
              << ", value=" << storage.read("order").value_or("") << "\n";
}

}  // namespace archdesign::test
