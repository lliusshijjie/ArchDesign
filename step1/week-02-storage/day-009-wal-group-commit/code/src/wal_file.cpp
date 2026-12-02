#include "wal_file.hpp"

#include <cerrno>
#include <system_error>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace mini_wal::detail {

File open_file(const std::filesystem::path& path, bool append) {
#ifdef _WIN32
    auto* file = ::_wfopen(path.c_str(), append ? L"ab" : L"rb");
#else
    auto* file = std::fopen(path.c_str(), append ? "ab" : "rb");
#endif
    if (file == nullptr) {
        throw std::system_error(errno, std::generic_category(), "open WAL");
    }
    return File{file};
}

void sync_file(std::FILE* file) {
#ifdef _WIN32
    const int result = ::_commit(::_fileno(file));
#else
    int result;
    do {
        result = ::fsync(::fileno(file));
    } while (result == -1 && errno == EINTR);
#endif
    if (result != 0) {
        throw std::system_error(errno, std::generic_category(), "sync WAL");
    }
}

}  // namespace mini_wal::detail
