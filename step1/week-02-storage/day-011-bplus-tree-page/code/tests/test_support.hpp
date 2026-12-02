#pragma once

#include <string>
#include <vector>

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*run)();
};

const std::vector<TestCase>& test_cases();

}  // namespace archdesign::test
