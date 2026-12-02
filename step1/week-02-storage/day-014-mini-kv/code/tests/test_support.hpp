#pragma once

#include <string>
#include <vector>
#include <filesystem>

namespace archdesign::test {

void check(bool condition, const std::string& message);

class TempDir {
public:
    TempDir();

    ~TempDir();

    [[nodiscard]] const std::filesystem::path& path() const;

private:
    std::filesystem::path path_;
};

struct TestCase {
    const char* name;
    void (*run)();
};

const std::vector<TestCase>& test_cases();

}  // namespace archdesign::test
