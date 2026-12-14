#include "test_support.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

}  // namespace archdesign::test
