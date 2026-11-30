// bloom.hpp
//
// 一个最小 Bloom filter：只回答「可能存在」或「一定不存在」。
// 缓存穿透用它挡掉大量不存在的 key；假阳性会多查一次 DB，但不会漏。

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace archdesign {

class BloomFilter {
public:
    explicit BloomFilter(std::size_t bits = 4096, int hashes = 3);

    void add(std::string_view key);
    bool might_contain(std::string_view key) const;
    std::size_t bits() const;
    std::size_t added() const;

private:
    std::uint64_t hash(std::string_view key, std::uint64_t seed) const;

    std::vector<std::uint64_t> words_;
    std::size_t bits_;
    int hashes_;
    std::size_t added_ = 0;
};

}  // namespace archdesign
