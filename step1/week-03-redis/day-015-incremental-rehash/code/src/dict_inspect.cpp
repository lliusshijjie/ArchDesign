#include "incremental_dict.hpp"

#include <algorithm>
#include <utility>

namespace archdesign {

IncrementalDict::Stats IncrementalDict::stats() const {
    Stats result;
    result.slots[0] = tables_[0].buckets.size();
    result.slots[1] = tables_[1].buckets.size();
    result.used[0] = tables_[0].used;
    result.used[1] = tables_[1].used;
    result.rehash_index = rehash_index_;
    result.buckets_moved = buckets_moved_;
    result.entries_moved = entries_moved_;
    result.steps = steps_;
    result.max_buckets_per_step = max_buckets_per_step_;
    result.empty_buckets_skipped = empty_buckets_skipped_;
    result.step_time_ns = step_time_ns_;
    result.max_step_time_ns = max_step_time_ns_;
    return result;
}

std::size_t IncrementalDict::longest_chain() const {
    std::size_t longest = 0;
    for (const Table& table : tables_) {
        for (const std::list<Entry>& bucket : table.buckets) {
            longest = std::max(longest, bucket.size());
        }
    }
    return longest;
}

std::size_t IncrementalDict::count_entries() const {
    std::size_t total = 0;
    for (const Table& table : tables_) {
        for (const std::list<Entry>& bucket : table.buckets) {
            total += bucket.size();
        }
    }
    return total;
}

std::vector<std::vector<std::string>> IncrementalDict::bucket_keys(int table) const {
    std::vector<std::vector<std::string>> result;
    result.reserve(tables_[table].buckets.size());
    for (const std::list<Entry>& bucket : tables_[table].buckets) {
        std::vector<std::string> keys;
        keys.reserve(bucket.size());
        for (const Entry& entry : bucket) {
            keys.push_back(entry.key);
        }
        result.push_back(std::move(keys));
    }
    return result;
}

}  // namespace archdesign
