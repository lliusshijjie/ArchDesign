#include "scenarios.hpp"

#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: hnsw_search_lab layers|detour|disconnected|cutoff|limits\n";
        return 1;
    }
    return run_scenario(argv[1]) ? 0 : 1;
}
