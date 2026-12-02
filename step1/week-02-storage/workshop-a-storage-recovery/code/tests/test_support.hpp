#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace arch::test {

class TempDir {
public:
    TempDir();

    ~TempDir();

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const;

private:
    std::filesystem::path path_;
};

// 键单调递增，避免“重复写同一个 key 导致 memtable 不再增长”；
// 每隔 delete_every 次删一个更早的 key，用来看 tombstone 会不会复活。
struct Workload {
    std::size_t ops = 120;
    std::size_t value_size = 24;
    std::size_t delete_every = 0;

    [[nodiscard]] std::string key(std::size_t index) const;

    [[nodiscard]] bool is_delete(std::size_t index) const;

    [[nodiscard]] std::string target(std::size_t index) const;

    [[nodiscard]] std::string value(std::size_t index) const;
};

double ms_since(std::chrono::steady_clock::time_point start);
std::uint64_t file_size_of(const std::filesystem::path& path);
std::string format_ms(double value);

bool bench_write_amplification();
bool bench_latency();
bool bench_recovery();

}  // namespace arch::test
