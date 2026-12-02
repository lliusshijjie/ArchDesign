#include "test_support.hpp"
#include "incremental_dict.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>

namespace archdesign::test {

// 9. 没在 rehash 时，SCAN 不重不漏。
void test_scan_stable() {
    IncrementalDict dict;
    for (int i = 0; i < 1000; ++i) {
        dict.insert(key_of(i), value_of(i));
    }
    dict.rehash_milliseconds(1000);
    check(!dict.rehashing(), "the scan test wants a stable table");

    std::map<std::string, int> seen;
    std::uint64_t cursor = 0;
    std::size_t rounds = 0;
    do {
        cursor = dict.scan(cursor, [&seen](const IncrementalDict::Entry& entry) {
            ++seen[entry.key];
        });
        check(++rounds < 100000, "scan must terminate");
    } while (cursor != 0);

    check(seen.size() == 1000, "every key must be visited");
    for (const auto& item : seen) {
        check(item.second == 1, "a stable table must not return duplicates");
    }
}

// 10. rehash 期间（甚至扫描途中又扩容）SCAN 不能漏掉旧 key。
void test_scan_during_rehash() {
    IncrementalDict dict;
    for (int i = 0; i < 4096; ++i) {
        dict.insert(key_of(i), value_of(i));
    }
    // 4096 次插入可能已经把上一次 rehash 排空了；这里显式制造一次大表迁移，
    // 让 SCAN 一定跨越“两张表”的状态。
    if (!dict.rehashing()) {
        check(dict.expand(dict.slots(0) * 2), "force a large rehash before scanning");
    }
    check(dict.rehashing(), "expected an in-flight rehash");

    std::set<std::string> seen;
    std::size_t visits = 0;
    std::uint64_t cursor = 0;
    std::size_t rounds = 0;
    int inserted = 0;
    do {
        cursor = dict.scan(cursor, [&](const IncrementalDict::Entry& entry) {
            seen.insert(entry.key);
            ++visits;
        });
        // 两次 scan 之间：插入新 key（可能触发扩容），再让 rehash 前进一格。
        if (rounds % 3 == 0 && inserted < 500) {
            const int index = 4096 + inserted;
            check(dict.insert(key_of(index), value_of(index)), "insert during scan");
            ++inserted;
        }
        dict.find(key_of(1));
        check(++rounds < 100000, "scan must terminate");
    } while (cursor != 0);

    check(cursor == 0, "the cursor must eventually return to zero");
    check(visits >= 4096, "all entries must be emitted");
    for (int i = 0; i < 4096; ++i) {
        // 只保证“至少一次”：rehash 期间同一个 key 可能被访问两次。
        check(seen.count(key_of(i)) >= 1, "an element present for the whole scan must appear");
    }
}

}  // namespace archdesign::test
