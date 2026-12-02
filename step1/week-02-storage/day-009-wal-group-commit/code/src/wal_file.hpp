#pragma once

#include <cstdio>
#include <filesystem>
#include <memory>

namespace mini_wal::detail {

struct CloseFile {
    void operator()(std::FILE* file) const noexcept { std::fclose(file); }
};

using File = std::unique_ptr<std::FILE, CloseFile>;

File open_file(const std::filesystem::path& path, bool append);
void sync_file(std::FILE* file);

}  // namespace mini_wal::detail
