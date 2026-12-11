#include "lifecycle_scenarios.hpp"

#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: lifecycle_lab shutdown-drain|eof-order|pending-task\n";
        return 1;
    }
    return run_lifecycle_scenario(argv[1]) ? 0 : 1;
}
