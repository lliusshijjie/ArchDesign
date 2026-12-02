#pragma once

#include <array>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>

namespace mini_wal::test {

namespace fs = std::filesystem;

void require(bool condition, const char* message);

template <class Error, class Action>
void require_error(Action action, std::string_view message) {
    try {
        action();
    } catch (const Error& error) {
        require(std::string_view{error.what()}.find(message) != std::string_view::npos,
                error.what());
        return;
    }
    throw std::runtime_error("expected error: " + std::string(message));
}

class TempWal {
public:
    TempWal();

    TempWal(const TempWal&) = delete;
    TempWal& operator=(const TempWal&) = delete;
    ~TempWal();

    const fs::path& path() const;

private:
    void cleanup() const;

    fs::path directory_;
    fs::path path_;
};

struct Scenario {
    std::string_view name;
    void (*run)();
};

const std::array<Scenario, 4>& scenarios();

}  // namespace mini_wal::test
