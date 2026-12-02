#include "wal_record.hpp"

#include <cerrno>
#include <stdexcept>
#include <string>
#include <system_error>

namespace mini_wal {

Recovery recover(const std::filesystem::path& path) {
    auto file = detail::open_file(path, false);
    Recovery state;
    detail::Frame frame{};
    for (;;) {
        const auto bytes = std::fread(frame.data(), 1, frame.size(), file.get());
        if (bytes != frame.size()) {
            if (std::ferror(file.get()) != 0) {
                throw std::system_error(errno, std::generic_category(), "read WAL");
            }
            state.short_tail = bytes != 0;
            return state;
        }

        const auto expected = detail::read_le<std::uint32_t>(frame.data() + detail::payload_size);
        if (detail::crc32(std::span{frame}.first(detail::payload_size)) != expected) {
            throw std::runtime_error("WAL checksum mismatch at byte " +
                                     std::to_string(state.valid_bytes));
        }
        const auto lsn = detail::read_le<Lsn>(frame.data());
        if (lsn != state.last_lsn + 1) {
            throw std::runtime_error("non-consecutive WAL LSN");
        }

        const auto key = detail::read_le<std::uint32_t>(frame.data() + 8);
        const auto value = detail::read_le<std::uint32_t>(frame.data() + 12);
        state.values[key] = value;
        state.last_lsn = lsn;
        state.valid_bytes += frame.size();
    }
}

}  // namespace mini_wal
