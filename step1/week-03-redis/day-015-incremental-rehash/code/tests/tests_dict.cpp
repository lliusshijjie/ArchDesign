#include "test_support.hpp"
#include "incremental_dict.hpp"

#include <cstddef>

namespace archdesign::test {

// 1. 基本语义：插入、查找、重复插入、删除、不存在。
void test_basic() {
    IncrementalDict dict;
    check(dict.slots(0) == 0, "a fresh dict must not allocate a table");
    check(dict.size() == 0, "a fresh dict must be empty");

    for (int i = 0; i < 1000; ++i) {
        check(dict.insert(key_of(i), value_of(i)), "insert of a new key must succeed");
    }
    check(dict.size() == 1000, "size after 1000 inserts");

    for (int i = 0; i < 1000; ++i) {
        const auto* entry = dict.find(key_of(i));
        check(entry != nullptr, "every inserted key must be found");
        check(entry->value == value_of(i), "value must round-trip");
    }
    check(dict.find("nope") == nullptr, "a missing key must not be found");

    check(!dict.insert(key_of(7), "dup"), "duplicate insert must be rejected");
    check(dict.size() == 1000, "a rejected insert must not change size");
    check(dict.find(key_of(7))->value == value_of(7), "a rejected insert must not overwrite");

    for (int i = 0; i < 1000; i += 2) {
        check(dict.erase(key_of(i)), "erase of an existing key must succeed");
    }
    check(dict.size() == 500, "size after erasing half");
    for (int i = 0; i < 1000; ++i) {
        const bool expected = (i % 2) == 1;
        check((dict.find(key_of(i)) != nullptr) == expected, "membership after erase");
    }
    check(!dict.erase("nope"), "erasing a missing key must fail");
}

// 4. rehash 期间查找必须同时看旧表和新表，并最终把 rehash 排空。
void test_lookup_both_tables() {
    IncrementalDict dict;
    for (int i = 0; i < 5000; ++i) {
        dict.insert(key_of(i), value_of(i));
    }
    check(dict.rehashing(), "expected an in-flight rehash");
    check(dict.used(0) > 0 && dict.used(1) > 0, "both tables must hold entries");

    for (int i = 0; i < 5000; ++i) {
        const auto* entry = dict.find(key_of(i));
        check(entry != nullptr, "a lookup during rehash must find keys in either table");
        check(entry->value == value_of(i), "value must survive the move");
    }
    check(!dict.rehashing(), "lookups alone must be able to drain the rehash");
    check(dict.size() == 5000, "nothing may be lost while draining");
}

// 5. 暂停期间的新写入落在新表，且不会推进游标。
void test_insert_new_table() {
    IncrementalDict dict;
    for (int i = 0; i < 5; ++i) {
        dict.insert(key_of(i), value_of(i));
    }
    check(dict.rehashing(), "rehash must be running");

    const std::size_t used1 = dict.used(1);
    {
        const RehashPause pause(dict);
        check(dict.insert("late", "42"), "insert while paused must succeed");
        check(dict.used(1) == used1 + 1, "a new key must land in the new table");
        check(dict.used(0) == 4, "the old table must not receive new keys");
        check(dict.rehash_index() == 0, "a paused rehash must not advance");
        check(dict.find("late") != nullptr, "find must work while paused");
    }
    check(dict.find("late") != nullptr, "the new key must still be there after resume");
}

// 6. 暂停期间可以从旧表和新表删除；两张表都空了也要正确收尾。
void test_erase_both_tables() {
    IncrementalDict dict;
    for (int i = 0; i < 5; ++i) {
        dict.insert(key_of(i), value_of(i));
    }
    check(dict.rehashing(), "rehash must be running");

    {
        const RehashPause pause(dict);
        check(dict.erase(key_of(4)), "erase the key that lives in the new table");
        check(dict.used(1) == 0, "the new table must be empty");
        check(dict.erase(key_of(0)), "erase a key that still lives in the old table");
        check(dict.used(0) == 3, "the old table count must drop");

        for (int i = 1; i < 4; ++i) {
            check(dict.erase(key_of(i)), "erase the rest of the old table");
        }
        check(dict.size() == 0, "everything is erased");
        check(dict.used(0) == 0 && dict.used(1) == 0, "both tables are empty");
        check(dict.rehashing(), "the cursor is still set until the next step");
    }

    // find() 在空字典上会直接返回，所以要显式走一步来收尾。
    check(!dict.rehash_buckets(1), "an empty old table must finish the rehash");
    check(!dict.rehashing(), "the cursor must be cleared");
    check(dict.slots(0) == 8, "the new table is promoted");
    check(dict.find("anything") == nullptr, "an empty dict returns null");
}

}  // namespace archdesign::test
