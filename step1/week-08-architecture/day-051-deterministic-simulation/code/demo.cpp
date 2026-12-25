// demo.cpp
//
// Day 51 确定性模拟测试演示。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    std::uint64_t found_seed = 0;
    for (std::uint64_t s = 1; s <= 30; ++s) {
        auto rep = run_replicated_register_sim(s, true);
        if (!rep.check.ok) {
            found_seed = s;
            std::cout << "[buggy] seed=" << s << " violation detected: " << rep.check.reason
                      << " (ops=" << rep.history.size() << ", digest=" << rep.trace_digest << ")\n";
            break;
        }
    }
    if (found_seed != 0) {
        auto fixed = run_replicated_register_sim(found_seed, false);
        std::cout << "[fixed] seed=" << found_seed
                  << " linearizable=" << (fixed.check.ok ? "true" : "false")
                  << " (ops=" << fixed.history.size() << ")\n";
    }
}

}  // namespace archdesign::test
