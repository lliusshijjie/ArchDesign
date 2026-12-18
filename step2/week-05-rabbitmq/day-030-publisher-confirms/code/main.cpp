#include "confirm_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "confirm-ordering") {
            return runConfirmOrderingScenario();
        }
        if (mode == "mandatory-return-before-ack") {
            return runMandatoryReturnBeforeAckScenario();
        }
        if (mode == "disconnect-indoubt-resend") {
            return runDisconnectIndoubtResendScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [confirm-ordering|mandatory-return-before-ack|disconnect-indoubt-resend|all]\n";
    return 1;
}
