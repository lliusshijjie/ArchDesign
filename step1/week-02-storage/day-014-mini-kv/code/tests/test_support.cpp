#include "test_support.hpp"

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <system_error>

namespace archdesign::test {

void check(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

TempDir::TempDir() {
    static std::atomic<unsigned long long> counter{0};
    const auto stamp =
        std::chrono::steady_clock::now().time_since_epoch().count();
    path_ = std::filesystem::temp_directory_path() /
            ("archdesign-mini-kv-" + std::to_string(stamp) + "-" +
             std::to_string(counter.fetch_add(1)));
    std::filesystem::remove_all(path_);
}

TempDir::~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path_, ec);
}

const std::filesystem::path& TempDir::path() const {
    return path_;
}

}  // namespace archdesign::test
