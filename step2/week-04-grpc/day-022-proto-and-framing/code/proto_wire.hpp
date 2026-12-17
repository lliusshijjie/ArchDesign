#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// 模拟一个典型的 proto3 消息定义：
// message OrderEvent {
//   uint64 seq = 1;
//   string symbol = 2;
//   sint64 price_ticks = 3;
//   bytes payload = 4;
// }
struct OrderEvent {
    uint64_t seq = 0;
    std::string symbol;
    int64_t price_ticks = 0;
    std::string payload;

    bool operator==(const OrderEvent&) const = default;
};

// Base-128 Varint 编解码（与 Protobuf wire format 一致）。
void encodeVarint(uint64_t value, std::string& out);
bool decodeVarint(std::string_view input, size_t& offset, uint64_t& value);

// 按 proto3 默认值省略规则编码：全默认字段时输出严格为 0 字节。
std::string encodeOrderEvent(const OrderEvent& msg);

// 解码一段独立的 Protobuf 字节；支持乱序字段及跳过未知字段。
bool decodeOrderEvent(std::string_view bytes, OrderEvent& out, std::string& err);
