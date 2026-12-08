#include "backpressure_scenarios.hpp"

#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: write_backpressure_lab normal-vs-slow|backpressure-cap|order-and-epipe\n";
        return 1;
    }
    return run_backpressure_scenario(argv[1]) ? 0 : 1;
}
