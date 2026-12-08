#include "timer_scenarios.hpp"

#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: eventfd_timers_lab wakeup-order|blocking-delay|repeat-cancel\n";
        return 1;
    }
    return run_timer_scenario(argv[1]) ? 0 : 1;
}
