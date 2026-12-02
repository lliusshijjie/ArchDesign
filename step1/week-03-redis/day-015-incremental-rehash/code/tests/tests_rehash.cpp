#include "test_support.hpp"
#include "incremental_dict.hpp"

#include <cstddef>

namespace archdesign::test {

// 2. 扩容是渐进的：第 5 次插入只“开个头”，不会把 4 个桶一次搬完。
void test_growth() {
    IncrementalDict dict;
    for (int i = 0; i < 4; ++i) {
        dict.insert(key_of(i), value_of(i));
    }
    check(!dict.rehashing(), "4 keys fit in 4 buckets, no rehash yet");
    check(dict.slots(0) == 4, "initial table size is DICT_HT_INITIAL_SIZE");

    dict.insert(key_of(4), value_of(4));
    check(dict.rehashing(), "the 5th insert must start a rehash");
    check(dict.slots(0) == 4 && dict.slots(1) == 8, "the new table is twice as large");
    check(dict.rehash_index() == 0, "the cursor starts at bucket 0");
    check(dict.used(0) == 4 && dict.used(1) == 1, "the entry goes to the new table");

    const std::size_t before = dict.stats().buckets_moved;
    dict.find(key_of(0));
    const std::size_t after = dict.stats().buckets_moved;
    check(after >= before, "lookup must not move buckets backwards");
    check(after - before <= 1, "one lookup moves at most one bucket");
}

// 3. 任何单次操作都不会搬完整张表。
void test_no_stall() {
    IncrementalDict dict;
    for (int i = 0; i < 20000; ++i) {
        dict.insert(key_of(i), value_of(i));
        check(dict.stats().max_buckets_per_step <= 1,
              "a single insert must never move more than one bucket");
    }
    check(dict.size() == 20000, "all inserts must be accounted for");
    check(dict.count_entries() == dict.size(), "used counters must match the real entry count");
    check(dict.rehashing(), "20k inserts should leave a large rehash in progress");
}

// 7. 缩容走同一套机制：负载因子低于 10% 时，表缩到能装下 used 的 2 的幂。
void test_shrink() {
    IncrementalDict dict;
    for (int i = 0; i < 1024; ++i) {
        dict.insert(key_of(i), value_of(i));
    }
    dict.rehash_milliseconds(1000);
    check(!dict.rehashing(), "the growth rehash must be drained");
    check(dict.slots(0) == 1024, "table size after 1024 inserts");
    check(dict.size() == 1024, "entry count");

    for (int i = 0; i < 1000; ++i) {
        check(dict.erase(key_of(i)), "erase most of the table");
    }
    check(dict.size() == 24, "24 keys left");
    check(dict.needs_shrink(), "load factor is below 10%");

    check(dict.shrink(), "shrink must start a rehash");
    check(dict.rehashing(), "shrink is incremental too");
    check(dict.slots(1) == 32, "the new table is the next power of two >= used");
    check(dict.find(key_of(1000)) != nullptr, "old keys are still reachable during shrink");

    dict.rehash_milliseconds(1000);
    check(!dict.rehashing(), "the shrink rehash must be drained");
    check(dict.slots(0) == 32, "the smaller table is promoted");
    for (int i = 1000; i < 1024; ++i) {
        check(dict.find(key_of(i)) != nullptr, "survivors must survive the shrink");
    }
}

// 8. 时间预算版本能在有限预算内排空大表，且不丢条目。
void test_time_budget() {
    IncrementalDict dict;
    for (int i = 0; i < 50000; ++i) {
        dict.insert(key_of(i), value_of(i));
    }
    check(dict.rehashing(), "expected an in-flight rehash");

    const std::size_t before = dict.size();
    int rounds = 0;
    while (dict.rehashing() && rounds < 1000) {
        dict.rehash_milliseconds(1);
        ++rounds;
    }
    check(!dict.rehashing(), "the rehash must finish");
    check(dict.size() == before, "no entry may be lost");
    check(dict.count_entries() == before, "the real entry count must match used");
    for (int i = 0; i < 50000; ++i) {
        check(dict.find(key_of(i)) != nullptr, "all keys must still be reachable");
    }
}

}  // namespace archdesign::test
