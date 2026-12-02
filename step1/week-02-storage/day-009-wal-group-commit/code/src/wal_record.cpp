#include "wal_record.hpp"

namespace mini_wal::detail {

template <class UInt>
void write_le(unsigned char* output, UInt value) {
    for (std::size_t i = 0; i < sizeof(UInt); ++i) {
        output[i] = static_cast<unsigned char>(value & 0xffU);
        value >>= 8;
    }
}

std::uint32_t crc32(std::span<const unsigned char> bytes) {
    std::uint32_t crc = 0xffffffffU;
    for (const auto byte : bytes) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) {
            const auto polynomial = (crc & 1U) != 0 ? 0xedb88320U : 0U;
            crc = (crc >> 1) ^ polynomial;
        }
    }
    return ~crc;
}

Frame encode(Lsn lsn, Put put) {
    Frame frame{};
    write_le(frame.data(), lsn);
    write_le(frame.data() + 8, put.key);
    write_le(frame.data() + 12, put.value);
    write_le(frame.data() + payload_size, crc32(std::span{frame}.first(payload_size)));
    return frame;
}

}  // namespace mini_wal::detail
