// test_support.cpp
//
// Day 51 测试断言辅助实现。

#include "tests/test_support.hpp"

#include <stdexcept>

namespace archdesign::test {

void check(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

}  // namespace archdesign::test
