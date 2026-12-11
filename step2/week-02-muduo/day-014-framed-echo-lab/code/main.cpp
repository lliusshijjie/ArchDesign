#include "review_scenarios.hpp"

#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: framed_echo_lab framing|slow-isolation|disconnect-cleanup\n";
        return 1;
    }
    return run_review_scenario(argv[1]) ? 0 : 1;
}
