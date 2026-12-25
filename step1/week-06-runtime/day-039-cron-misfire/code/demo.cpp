// demo.cpp
//
// 演示三种 Misfire 策略、并发策略与双调度器槽位去重+租约接管。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    const EpochMin start = to_epoch_min(2026, 1, 1, 0, 0);
    std::cout << "== 1. Misfire 策略对比（错过 5, 10, 15, 20 共 4 次触发） ==\n";
    for (auto [name, policy] : std::vector<std::pair<const char*, MisfirePolicy>>{
             {"Ignore     ", MisfirePolicy::Ignore},
             {"FireOnceNow", MisfirePolicy::FireOnceNow},
             {"DoNothing  ", MisfirePolicy::DoNothing}}) {
        TriggerStore st;
        CronScheduler sc("n1", st);
        (void)sc.register_job({"j", "*/5 * * * *", policy, ConcurrencyPolicy::Allow, 1, 0, 5, 100},
                              start);
        const auto runs = sc.tick(start + 22);
        std::cout << "  " << name << " -> triggered=" << runs.size() << "\n";
    }

    std::cout << "\n== 2. 双节点分布式去重与过期接管 ==\n";
    TriggerStore shared;
    CronScheduler a("node-a", shared);
    CronScheduler b("node-b", shared);
    JobSpec spec{"billing", "*/5 * * * *", MisfirePolicy::FireOnceNow, ConcurrencyPolicy::Allow, 1, 0, 5, 100};
    (void)a.register_job(spec, start);
    (void)b.register_job(spec, start);
    const auto ra = a.tick(start + 5);
    const auto rb = b.tick(start + 5);
    std::cout << "  node-a claimed=" << ra.size() << ", node-b claimed=" << rb.size() << "\n";
    const auto takeover = shared.claim_slot("billing", start + 5, "node-b", 5, start + 10);
    std::cout << "  after lease expiry -> node-b takeover attempt=" << takeover->attempt
              << ", node-a stale complete=" << a.complete(ra[0])
              << ", node-b complete=" << b.complete(*takeover) << "\n";
}

}  // namespace archdesign::test
