#include "quantization_lab.hpp"

#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: quantization_lab ordering|coverage|clipping\n";
        return 1;
    }
    return run_quantization_scenario(argv[1]) ? 0 : 1;
}
