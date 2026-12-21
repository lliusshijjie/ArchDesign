#include "key_group_partitioner.hpp"

#include <stdexcept>

KeyGroupPartitioner::KeyGroupPartitioner(int max_parallelism)
    : max_parallelism_(max_parallelism)
{
    if (max_parallelism_ <= 0) {
        throw std::invalid_argument("max_parallelism must be positive");
    }
}

int KeyGroupPartitioner::maxParallelism() const
{
    return max_parallelism_;
}

std::uint64_t KeyGroupPartitioner::fnv1aHash(const std::string& key)
{
    std::uint64_t hash = 14695981039346656037ULL;
    for (unsigned char ch : key) {
        hash ^= static_cast<std::uint64_t>(ch);
        hash *= 1099511628211ULL;
    }
    return hash;
}

std::uint64_t KeyGroupPartitioner::murmurMix(std::uint64_t value)
{
    value ^= value >> 33;
    value *= 0xff51afd7ed558ccdULL;
    value ^= value >> 33;
    value *= 0xc4ceb9fe1a85ec53ULL;
    value ^= value >> 33;
    return value;
}

int KeyGroupPartitioner::keyGroupForKey(const std::string& key) const
{
    const std::uint64_t mixed = murmurMix(fnv1aHash(key));
    return static_cast<int>(mixed % static_cast<std::uint64_t>(max_parallelism_));
}

int KeyGroupPartitioner::subtaskForKeyGroup(int key_group, int parallelism) const
{
    if (parallelism <= 0 || parallelism > max_parallelism_) {
        throw std::invalid_argument("parallelism must be in [1, max_parallelism]");
    }
    if (key_group < 0 || key_group >= max_parallelism_) {
        throw std::out_of_range("key_group out of range");
    }
    return static_cast<int>(
        (static_cast<std::int64_t>(key_group) * static_cast<std::int64_t>(parallelism)) /
        static_cast<std::int64_t>(max_parallelism_));
}

int KeyGroupPartitioner::subtaskForKey(const std::string& key, int parallelism) const
{
    return subtaskForKeyGroup(keyGroupForKey(key), parallelism);
}
