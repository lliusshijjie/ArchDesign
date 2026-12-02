// tests_page_records.cpp
//
// Day 11 的 slotted page 测试：有序插入、查找、删除/compact、
// 序列化回读和页分裂。

#include "test_support.hpp"
#include "slotted_page.hpp"

#include <cstdint>
#include <string>

namespace archdesign::test {

using archdesign::SlottedPage;

void test_insert_find_scan() {
    SlottedPage page(1);

    check(page.insert("c", "3"), "insert c");
    check(page.insert("a", "1"), "insert a");
    check(page.insert("e", "5"), "insert e");
    check(page.insert("b", "2"), "insert b");
    check(page.insert("d", "4"), "insert d");
    check(!page.insert("c", "duplicate"), "duplicate key should fail");

    check(page.size() == 5, "five records expected");
    check(page.find("a") == std::optional<std::string>("1"), "find a");
    check(page.find("c") == std::optional<std::string>("3"), "find c");
    check(page.find("x") == std::nullopt, "missing key");

    const auto entries = page.entries();
    check(entries.size() == 5, "entries size");
    const std::vector<std::string> expected_keys = {"a", "b", "c", "d", "e"};
    for (std::size_t i = 0; i < expected_keys.size(); ++i) {
        check(entries[i].first == expected_keys[i], "entries should be sorted");
    }
}

void test_delete_and_compact() {
    SlottedPage page(2);

    for (int i = 0; i < 60; ++i) {
        const auto key = "key-" + std::to_string(i);
        check(page.insert(key, std::string(20, 'v')), "insert for delete test");
    }

    for (int i = 0; i < 60; i += 2) {
        const auto key = "key-" + std::to_string(i);
        check(page.erase(key), "erase existing key");
        check(page.find(key) == std::nullopt, "erased key should be gone");
    }

    check(page.size() == 30, "half records should remain");
    check(page.fragmentation() > 0, "deleted records should leave holes");

    page.compact();
    check(page.fragmentation() == 0, "compact should remove fragmentation");
    check(page.size() == 30, "compact should preserve records");
    check(page.find("key-1") == std::optional<std::string>(std::string(20, 'v')),
          "odd key should remain after compact");

    check(page.insert("key-new", "value"), "insert after compact");
    check(page.find("key-new") == std::optional<std::string>("value"),
          "find after compact insert");
}

void test_variable_length_records() {
    SlottedPage page(20);
    check(page.insert("aa", std::string(100, 'a')), "long value");
    check(page.insert("bb", "b"), "short value");
    check(page.insert("cc", std::string(500, 'c')), "longer value");

    check(page.find("aa")->size() == 100, "long value size");
    check(page.find("bb") == std::optional<std::string>("b"), "short value");
    check(page.find("cc")->size() == 500, "longer value size");
    check(page.entries().size() == 3, "variable records count");
}

}  // namespace archdesign::test
