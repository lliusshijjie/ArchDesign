#include "echo_scenarios.hpp"

#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: reactor_echo_lab idle-active|lt-unread|tie-eof\n";
        return 1;
    }
    return run_reactor_scenario(argv[1]) ? 0 : 1;
}
