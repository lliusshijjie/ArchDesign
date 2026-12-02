#pragma once

#include "mini_wal.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace mini_wal::detail {

// Little-endian frame: LSN (8), key (4), value (4), CRC32 (4).
inline constexpr std::size_t payload_size = 16;
using Frame = std::array<unsigned char, 20>;

template <class UInt>
UInt read_le(const unsigned char* input) {
    UInt value = 0;
    for (std::size_t i = 0; i < sizeof(UInt); ++i) {
        value |= static_cast<UInt>(input[i]) << (8 * i);
    }
    return value;
}

std::uint32_t crc32(std::span<const unsigned char> bytes);
Frame encode(Lsn lsn, Put put);

}  // namespace mini_wal::detail
