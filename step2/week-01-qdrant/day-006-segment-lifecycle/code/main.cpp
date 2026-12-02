#include "lifecycle_lab.hpp"

#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: segment_lifecycle_lab publish|versions|cancel\n";
        return 1;
    }
    return run_lifecycle_scenario(argv[1]) ? 0 : 1;
}
