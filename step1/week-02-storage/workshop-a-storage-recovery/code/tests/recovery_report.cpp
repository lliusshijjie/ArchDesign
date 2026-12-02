#include "recovery_scenarios.hpp"

#include <iomanip>
#include <iostream>

namespace arch::test {

void print_group(const std::string& title) {
    std::cout << "\n-- " << title << " --\n";
    std::cout << std::left << std::setw(34) << "SCENARIO" << std::right << std::setw(6) << "ACK"
              << std::setw(5) << "LOST" << std::setw(5) << "RES" << std::setw(7) << "TRUNC"
              << std::setw(7) << "REPLAY" << std::setw(9) << "REOPEN" << "  VERDICT\n";
}

void print_result(const Result& result) {
    std::cout << std::left << std::setw(34) << result.id << std::right << std::setw(6)
              << result.acked << std::setw(5) << result.lost << std::setw(5)
              << result.resurrected << std::setw(7) << result.truncated << std::setw(7)
              << result.replayed << std::setw(9) << format_ms(result.recovery_ms) << "  "
              << (result.passed ? (result.corruption_detected ? "PASS*" : "PASS") : "FAIL")
              << '\n';
    if (!result.passed || result.lost > 0 || result.corruption_detected ||
        result.unacked_applied > 0) {
        std::cout << "    " << result.name << " | " << result.note;
        if (result.unacked_applied > 0) {
            std::cout << "（另有 " << result.unacked_applied
                      << " 条未确认的操作已生效，属于允许的提交）";
        }
        std::cout << '\n';
    }
}

}  // namespace arch::test
