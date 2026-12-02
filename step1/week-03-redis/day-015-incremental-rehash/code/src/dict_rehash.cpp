#include "incremental_dict.hpp"

#include <algorithm>
#include <utility>

namespace archdesign {

bool IncrementalDict::expand(std::size_t min_slots) {
    if (rehashing()) {
        return false;
    }
    const std::size_t target = next_pow2(min_slots == 0 ? kMinSlots : min_slots);

    // 第一次插入：只是把表建出来，不算 rehash。
    if (tables_[0].buckets.empty()) {
        tables_[0].buckets.resize(target);
        return true;
    }
    // size 比现有元素还小，没有意义（Redis 的 _dictExpand 直接返回错误）。
    if (tables_[0].used > min_slots) {
        return false;
    }
    if (target == tables_[0].buckets.size()) {
        return false;
    }

    tables_[1].buckets.assign(target, std::list<Entry>{});
    tables_[1].used = 0;
    rehash_index_ = 0;
    return true;
}

bool IncrementalDict::needs_shrink() const {
    const std::size_t count = tables_[0].buckets.size();
    // 对应 htNeedsResize: size > 4 && used*100/size < 10。
    return count > kMinSlots && tables_[0].used * 100 < count * 10;
}

bool IncrementalDict::shrink() {
    if (rehashing()) {
        return false;
    }
    return expand(std::max<std::size_t>(tables_[0].used, kMinSlots));
}

void IncrementalDict::step() {
    if (pause_depth_ == 0) {
        rehash_buckets(1);
    }
}

std::size_t IncrementalDict::destination_index(std::string_view key,
                                               std::size_t old_index) const {
    if (slots(1) > slots(0)) {
        // 扩容：新掩码多了高位，必须用完整 hash 重新算落点。
        return static_cast<std::size_t>(hash(key)) & mask(1);
    }
    // 缩容：旧桶号本身就是 hash & mask_old，而 mask_new 是 mask_old 的子集，
    // 所以 hash & mask_new == old_index & mask_new，不必再算一次 hash。
    return old_index & mask(1);
}

void IncrementalDict::finish_rehash() {
    // 旧表一定空了：整张表被释放，新表“升格”为唯一的一张表。
    tables_[0] = std::move(tables_[1]);
    tables_[1] = Table{};
    rehash_index_ = -1;
}

void IncrementalDict::record_step(TimePoint start, std::size_t moved_buckets) {
    const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now() - start)
                             .count();
    const auto nanoseconds = static_cast<std::size_t>(elapsed);
    ++steps_;
    buckets_moved_ += moved_buckets;
    max_buckets_per_step_ = std::max(max_buckets_per_step_, moved_buckets);
    step_time_ns_ += nanoseconds;
    max_step_time_ns_ = std::max(max_step_time_ns_, nanoseconds);
}

bool IncrementalDict::rehash_buckets(std::size_t buckets) {
    if (buckets == 0 || pause_depth_ > 0 || !rehashing()) {
        return rehashing();
    }

    const TimePoint start = std::chrono::steady_clock::now();
    last_moved_bucket_ = -1;
    last_moved_entries_ = 0;
    std::size_t moved_buckets = 0;
    // 空桶上限：避免稀疏大表在一次调用里扫过成千上万个空桶，
    // 那样“渐进式”就退化成了“一次长停顿”。
    std::size_t empty_visits = buckets * kEmptyVisitFactor;
    std::vector<std::list<Entry>>& old_buckets = tables_[0].buckets;

    while (buckets > 0 && tables_[0].used != 0) {
        --buckets;
        std::size_t index = static_cast<std::size_t>(rehash_index_);

        while (index < old_buckets.size() && old_buckets[index].empty()) {
            ++index;
            ++rehash_index_;
            ++empty_buckets_skipped_;
            if (--empty_visits == 0) {
                record_step(start, moved_buckets);
                return true;
            }
        }
        if (index >= old_buckets.size()) {
            // 理论上不可达：used0 > 0 时一定还有非空桶。防御性收尾。
            finish_rehash();
            record_step(start, moved_buckets);
            return false;
        }

        // 整条链一起搬：不重新分配条目，只重接 next 指针。
        std::list<Entry>& bucket = old_buckets[index];
        const std::size_t entries = bucket.size();
        while (!bucket.empty()) {
            auto it = bucket.begin();
            const std::size_t destination = destination_index(it->key, index);
            tables_[1].buckets[destination].splice(tables_[1].buckets[destination].begin(),
                                                   bucket, it);
            ++tables_[1].used;
            --tables_[0].used;
        }
        ++rehash_index_;
        ++moved_buckets;
        last_moved_bucket_ = static_cast<std::int64_t>(index);
        last_moved_entries_ = entries;
        entries_moved_ += entries;
    }

    if (tables_[0].used == 0) {
        finish_rehash();
    }
    record_step(start, moved_buckets);
    return rehashing();
}

std::size_t IncrementalDict::rehash_milliseconds(int milliseconds) {
    if (pause_depth_ > 0 || !rehashing()) {
        return 0;
    }
    const TimePoint start = std::chrono::steady_clock::now();
    const std::size_t before = buckets_moved_;
    const int budget = milliseconds < 0 ? 0 : milliseconds;

    while (rehashing()) {
        rehash_buckets(100);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now() - start)
                                 .count();
        if (elapsed >= budget) {
            break;
        }
    }
    return buckets_moved_ - before;
}

void IncrementalDict::full_rehash_now() {
    if (!rehashing()) {
        return;
    }
    // 一次搬完。空桶预算也按桶数放大，确保真的搬完。
    rehash_buckets(slots(0) + 1);
}

}  // namespace archdesign
