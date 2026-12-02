#pragma once

#include <span>
#include <string>

namespace archdesign::test {

struct TestCase {
    const char* name;
    void (*run)();
};

void check(bool condition, const std::string& message);
std::string key_of(int index);
std::string value_of(int index);

std::span<const TestCase> test_cases();
void run_trace();
void run_bench();

}  // namespace archdesign::test
