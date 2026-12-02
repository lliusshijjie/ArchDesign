#include "test_support.hpp"

#include <stdexcept>

namespace archdesign::test {

void check(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::string key_of(int index) { return "key:" + std::to_string(index); }

std::string value_of(int index) { return "val:" + std::to_string(index); }

}  // namespace archdesign::test
