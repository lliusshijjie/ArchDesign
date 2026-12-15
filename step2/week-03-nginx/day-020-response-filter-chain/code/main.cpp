#include "filter_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    if (mode == "order-chunked") {
        return runOrderHeaderAndChunkedScenario();
    }
    if (mode == "order-compress") {
        return runOrderTransformVsCompressScenario();
    }
    if (mode == "flush-lastbuf") {
        return runFlushLastBufAndPostponeScenario();
    }
    if (mode == "all") {
        return runAllScenarios();
    }

    std::cerr << "Usage: " << argv[0]
              << " [order-chunked|order-compress|flush-lastbuf|all]\n";
    return 1;
}
