#include "proto_wire.hpp"

namespace {

constexpr uint8_t kWireVarint = 0;
constexpr uint8_t kWireFixed64 = 1;
constexpr uint8_t kWireLengthDelimited = 2;
constexpr uint8_t kWireFixed32 = 5;

uint64_t zigZagEncode(int64_t v)
{
    const uint64_t uv = static_cast<uint64_t>(v);
    const uint64_t sign_mask = (v < 0) ? ~uint64_t{0} : uint64_t{0};
    return (uv << 1) ^ sign_mask;
}

int64_t zigZagDecode(uint64_t n)
{
    const uint64_t sign_mask = uint64_t{0} - (n & 1ULL);
    return static_cast<int64_t>((n >> 1) ^ sign_mask);
}

void writeTag(uint32_t field_number, uint8_t wire_type, std::string& out)
{
    encodeVarint((static_cast<uint64_t>(field_number) << 3) | wire_type, out);
}

void writeLengthDelimited(uint32_t field_number, std::string_view data, std::string& out)
{
    writeTag(field_number, kWireLengthDelimited, out);
    encodeVarint(data.size(), out);
    out.append(data);
}

bool skipUnknownField(uint8_t wire_type, std::string_view input, size_t& offset, std::string& err)
{
    switch (wire_type) {
    case kWireVarint: {
        uint64_t dummy = 0;
        if (!decodeVarint(input, offset, dummy)) {
            err = "truncated varint in unknown field";
            return false;
        }
        return true;
    }
    case kWireFixed64:
        if (input.size() - offset < 8) {
            err = "truncated 64-bit field";
            return false;
        }
        offset += 8;
        return true;
    case kWireLengthDelimited: {
        uint64_t len = 0;
        if (!decodeVarint(input, offset, len) || len > input.size() - offset) {
            err = "truncated length-delimited field";
            return false;
        }
        offset += static_cast<size_t>(len);
        return true;
    }
    case kWireFixed32:
        if (input.size() - offset < 4) {
            err = "truncated 32-bit field";
            return false;
        }
        offset += 4;
        return true;
    default:
        err = "unsupported protobuf wire type";
        return false;
    }
}

}  // namespace

void encodeVarint(uint64_t value, std::string& out)
{
    while (value >= 0x80) {
        out.push_back(static_cast<char>((value & 0x7F) | 0x80));
        value >>= 7;
    }
    out.push_back(static_cast<char>(value));
}

bool decodeVarint(std::string_view input, size_t& offset, uint64_t& value)
{
    uint64_t result = 0;
    int shift = 0;
    while (offset < input.size()) {
        const uint8_t byte = static_cast<uint8_t>(input[offset++]);
        if (shift >= 64 || (shift == 63 && byte > 1)) {
            return false;
        }
        result |= static_cast<uint64_t>(byte & 0x7F) << shift;
        if ((byte & 0x80) == 0) {
            value = result;
            return true;
        }
        shift += 7;
    }
    return false;
}

std::string encodeOrderEvent(const OrderEvent& msg)
{
    std::string out;
    if (msg.seq != 0) {
        writeTag(1, kWireVarint, out);
        encodeVarint(msg.seq, out);
    }
    if (!msg.symbol.empty()) {
        writeLengthDelimited(2, msg.symbol, out);
    }
    if (msg.price_ticks != 0) {
        writeTag(3, kWireVarint, out);
        encodeVarint(zigZagEncode(msg.price_ticks), out);
    }
    if (!msg.payload.empty()) {
        writeLengthDelimited(4, msg.payload, out);
    }
    return out;
}

bool decodeOrderEvent(std::string_view bytes, OrderEvent& out, std::string& err)
{
    out = OrderEvent{};
    err.clear();

    size_t offset = 0;
    while (offset < bytes.size()) {
        uint64_t tag = 0;
        if (!decodeVarint(bytes, offset, tag) || tag == 0) {
            err = "invalid or truncated field tag";
            return false;
        }
        const uint32_t field_number = static_cast<uint32_t>(tag >> 3);
        const uint8_t wire_type = static_cast<uint8_t>(tag & 0x07);

        if (field_number == 1 && wire_type == kWireVarint) {
            if (!decodeVarint(bytes, offset, out.seq)) {
                err = "truncated seq varint";
                return false;
            }
        } else if (field_number == 2 && wire_type == kWireLengthDelimited) {
            uint64_t len = 0;
            if (!decodeVarint(bytes, offset, len) || len > bytes.size() - offset) {
                err = "truncated symbol field";
                return false;
            }
            out.symbol.assign(bytes.data() + offset, static_cast<size_t>(len));
            offset += static_cast<size_t>(len);
        } else if (field_number == 3 && wire_type == kWireVarint) {
            uint64_t zz = 0;
            if (!decodeVarint(bytes, offset, zz)) {
                err = "truncated price_ticks varint";
                return false;
            }
            out.price_ticks = zigZagDecode(zz);
        } else if (field_number == 4 && wire_type == kWireLengthDelimited) {
            uint64_t len = 0;
            if (!decodeVarint(bytes, offset, len) || len > bytes.size() - offset) {
                err = "truncated payload field";
                return false;
            }
            out.payload.assign(bytes.data() + offset, static_cast<size_t>(len));
            offset += static_cast<size_t>(len);
        } else {
            if (!skipUnknownField(wire_type, bytes, offset, err)) {
                return false;
            }
        }
    }
    return true;
}
