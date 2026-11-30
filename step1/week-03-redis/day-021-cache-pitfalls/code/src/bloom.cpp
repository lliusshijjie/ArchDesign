#include "bloom.hpp"

#include <algorithm>

namespace archdesign {

BloomFilter::BloomFilter(std::size_t bits, int hashes)
    : words_((std::max<std::size_t>(64, bits) + 63) / 64),
      bits_(std::max<std::size_t>(64, bits)),
      hashes_(std::max(1, hashes)) {}

std::uint64_t BloomFilter::hash(std::string_view key, std::uint64_t seed) const {
    std::uint64_t h = 1469598103934665603ULL ^ seed;
    for (unsigned char c : key) {
        h ^= c;
        h *= 1099511628211ULL;
        h ^= h >> 33;
    }
    return h;
}

void BloomFilter::add(std::string_view key) {
    const std::uint64_t h1 = hash(key, 0x9e3779b97f4a7c15ULL);
    const std::uint64_t h2 = hash(key, 0xc2b2ae3d27d4eb4fULL) | 1ULL;
    for (int i = 0; i < hashes_; ++i) {
        const std::uint64_t bit = (h1 + static_cast<std::uint64_t>(i) * h2) % bits_;
        words_[bit / 64] |= (1ULL << (bit % 64));
    }
    ++added_;
}

bool BloomFilter::might_contain(std::string_view key) const {
    const std::uint64_t h1 = hash(key, 0x9e3779b97f4a7c15ULL);
    const std::uint64_t h2 = hash(key, 0xc2b2ae3d27d4eb4fULL) | 1ULL;
    for (int i = 0; i < hashes_; ++i) {
        const std::uint64_t bit = (h1 + static_cast<std::uint64_t>(i) * h2) % bits_;
        if ((words_[bit / 64] & (1ULL << (bit % 64))) == 0) return false;
    }
    return true;
}

std::size_t BloomFilter::bits() const { return bits_; }

std::size_t BloomFilter::added() const { return added_; }

}  // namespace archdesign
