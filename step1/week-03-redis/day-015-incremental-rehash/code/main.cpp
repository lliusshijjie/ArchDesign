#include "tests/test_support.hpp"

#include <cstddef>
#include <exception>
#include <iostream>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);

    if (!args.empty() && args.front() == "--trace") {
        archdesign::test::run_trace();
        return 0;
    }
    if (!args.empty() && args.front() == "--bench") {
        archdesign::test::run_bench();
        return 0;
    }

    std::string selected;
    if (args.size() == 2 && args.front() == "--case") {
        selected = args[1];
    } else if (!args.empty()) {
        std::cerr << "usage: dict_demo [--trace|--bench|--case <name>]\n";
        return 2;
    }

    std::size_t ran = 0;
    std::size_t failed = 0;
    for (const auto& test : archdesign::test::test_cases()) {
        if (!selected.empty() && selected != test.name) {
            continue;
        }
        ++ran;
        try {
            test.run();
            std::cout << "[PASS] " << test.name << '\n';
        } catch (const std::exception& error) {
            ++failed;
            std::cout << "[FAIL] " << test.name << ": " << error.what() << '\n';
        }
    }

    if (ran == 0) {
        std::cerr << "unknown test case: " << selected << '\n';
        return 2;
    }
    if (failed != 0) {
        std::cout << failed << " of " << ran << " test(s) failed\n";
        return 1;
    }
    std::cout << "all " << ran << " test(s) passed\n";
    return 0;
}
