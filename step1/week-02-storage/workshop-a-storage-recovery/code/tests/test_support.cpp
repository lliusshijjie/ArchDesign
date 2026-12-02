#include "test_support.hpp"

#include <atomic>
#include <cstdio>
#include <stdexcept>
#include <system_error>

namespace arch::test {

namespace fs = std::filesystem;

TempDir::TempDir() {
    static std::atomic<unsigned long long> counter{0};
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path_ = fs::temp_directory_path() /
            ("archdesign-workshop-a-" + std::to_string(stamp) + "-" +
             std::to_string(counter.fetch_add(1)));
    std::error_code error;
    fs::remove_all(path_, error);
}

TempDir::~TempDir() {
    std::error_code error;
    fs::remove_all(path_, error);
}

const fs::path& TempDir::path() const { return path_; }

std::string Workload::key(std::size_t index) const {
    char buffer[24];
    std::snprintf(buffer, sizeof(buffer), "key-%06zu", index);
    return buffer;
}

bool Workload::is_delete(std::size_t index) const {
    return delete_every != 0 && index % delete_every == delete_every - 1 && index > 0;
}

std::string Workload::target(std::size_t index) const {
    // 删除一个更早写入的 key，保证“删除”之后不会又被重新写入。
    return is_delete(index) ? key(index / 2) : key(index);
}

std::string Workload::value(std::size_t index) const {
    std::string text = "v" + std::to_string(index) + "-";
    if (text.size() < value_size) {
        text.append(value_size - text.size(), 'x');
    }
    return text;
}

double ms_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
        .count();
}

std::uint64_t file_size_of(const fs::path& path) {
    std::error_code error;
    const auto bytes = fs::file_size(path, error);
    if (error) {
        throw std::runtime_error("cannot stat " + path.string());
    }
    return bytes;
}

std::string format_ms(double value) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.2f", value);
    return buffer;
}

}  // namespace arch::test
