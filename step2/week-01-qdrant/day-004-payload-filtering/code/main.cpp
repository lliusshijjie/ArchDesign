#include "filter_lab.hpp"

#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: payload_filter_lab routing|post-filter|connectivity\n";
        return 1;
    }
    return run_filter_scenario(argv[1]) ? 0 : 1;
}
