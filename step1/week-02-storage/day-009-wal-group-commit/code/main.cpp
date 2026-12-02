#include "tests/test_support.hpp"

#include <exception>
#include <iostream>

int main(int argc, char* argv[]) {
    const auto& scenarios = mini_wal::test::scenarios();
    try {
        if (argc == 1) {
            for (const auto& scenario : scenarios) {
                scenario.run();
            }
            std::cout << "\nAll " << scenarios.size() << " tests passed.\n";
            return 0;
        }
        if (argc == 2) {
            for (const auto& scenario : scenarios) {
                if (scenario.name == argv[1]) {
                    scenario.run();
                    return 0;
                }
            }
        }
        std::cerr << "usage: mini_wal_demo [batching|short-tail|corrupt-record|sync-failure]\n";
        return 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
