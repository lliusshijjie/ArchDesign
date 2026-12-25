// demo.cpp
//
// Day 54 多租户隔离演示。

#include <iostream>
#include <map>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    WeightedFairQueue q(10);
    q.register_tenant("enterprise", 3, 100);
    q.register_tenant("free", 1, 100);
    for (int i = 0; i < 60; ++i) {
        q.enqueue({"enterprise", i, 10});
        q.enqueue({"free", i, 10});
    }
    std::map<std::string, int> served;
    for (int i = 0; i < 40; ++i) {
        if (auto p = q.dequeue()) ++served[p->tenant];
    }
    std::cout << "[DRR 3:1] served enterprise=" << served["enterprise"]
              << " free=" << served["free"] << "\n";

    TenantIsolator iso(10.0, 4.0, 8, 200);
    iso.register_tenant("noisy", {10.0, 2.0, 8});
    iso.register_tenant("vip", {10.0, 2.0, 8});
    iso.try_acquire("noisy", 0);
    iso.try_acquire("noisy", 0);
    auto burst = iso.try_acquire("noisy", 0);
    auto vip = iso.try_acquire("vip", 10);
    auto reclaimed = iso.try_acquire("noisy", 20);
    std::cout << "[isolator] solo_borrow=" << (burst == AdmissionStatus::AllowedBorrowed)
              << " vip_guaranteed=" << (vip == AdmissionStatus::AllowedGuaranteed)
              << " noisy_reclaimed=" << (reclaimed == AdmissionStatus::ThrottledQuota) << "\n";
}

}  // namespace archdesign::test
