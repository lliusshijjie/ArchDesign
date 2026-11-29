#include "test_support.hpp"

#include <stdexcept>

namespace archdesign::test {

void check(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

std::vector<Field> fields(std::initializer_list<std::pair<std::string, std::string>> values) {
    std::vector<Field> out;
    for (const auto& [name, value] : values) out.push_back(Field{name, value});
    return out;
}

}  // namespace archdesign::test
