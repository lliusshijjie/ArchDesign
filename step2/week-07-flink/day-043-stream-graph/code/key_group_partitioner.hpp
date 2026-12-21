#pragma once

#include <cstdint>
#include <string>

class KeyGroupPartitioner {
public:
    explicit KeyGroupPartitioner(int max_parallelism = 128);

    int maxParallelism() const;
    int keyGroupForKey(const std::string& key) const;
    int subtaskForKeyGroup(int key_group, int parallelism) const;
    int subtaskForKey(const std::string& key, int parallelism) const;

private:
    static std::uint64_t murmurMix(std::uint64_t value);
    static std::uint64_t fnv1aHash(const std::string& key);

    int max_parallelism_ = 128;
};
