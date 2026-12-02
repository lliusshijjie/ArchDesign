#include "test_support.hpp"

#include <fstream>
#include <random>
#include <system_error>
#include <utility>

namespace mini_wal::test {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

TempWal::TempWal() {
    const auto base = fs::temp_directory_path();
    std::random_device random;
    for (int attempt = 0; attempt < 16; ++attempt) {
        auto directory = base / ("archdesign-day009-" + std::to_string(random()));
        auto path = directory / "demo.wal";
        if (fs::create_directory(directory)) {
            directory_ = std::move(directory);
            path_ = std::move(path);
            std::ofstream file(path_, std::ios::binary);
            file.close();
            if (!file) {
                cleanup();
                throw std::runtime_error("could not create WAL fixture");
            }
            return;
        }
    }
    throw std::runtime_error("could not reserve a temporary WAL directory");
}

TempWal::~TempWal() { cleanup(); }

const fs::path& TempWal::path() const { return path_; }

void TempWal::cleanup() const {
    std::error_code ignored;
    fs::remove(path_, ignored);
    fs::remove(directory_, ignored);
}

}  // namespace mini_wal::test
