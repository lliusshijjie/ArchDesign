// tests_page_structure.cpp
//
// Day 11 的 slotted page 测试：有序插入、查找、删除/compact、
// 序列化回读和页分裂。

#include "test_support.hpp"
#include "slotted_page.hpp"

#include <cstdint>
#include <cstdio>
#include <string>

namespace archdesign::test {

using archdesign::SlottedPage;

void test_serialize_roundtrip() {
    SlottedPage page(7);
    page.set_next_page(8);
    page.set_prev_page(6);

    check(page.insert("alpha", "one"), "insert alpha");
    check(page.insert("beta", "two"), "insert beta");
    check(page.insert("gamma", "three"), "insert gamma");

    const auto copy = SlottedPage::from_bytes(page.bytes());
    check(copy.page_id() == 7, "page id should survive");
    check(copy.next_page() == 8, "next link should survive");
    check(copy.prev_page() == 6, "prev link should survive");
    check(copy.size() == 3, "record count should survive");
    check(copy.find("beta") == std::optional<std::string>("two"),
          "value should survive serialization");
    check(copy.entries() == page.entries(), "entries should match");
}

void test_split() {
    SlottedPage page(10);

    int inserted = 0;
    for (int i = 0; i < 10000; ++i) {
        char key[16];
        std::snprintf(key, sizeof(key), "k%06d", i);
        if (!page.insert(key, std::string(24, 'x'))) {
            break;
        }
        ++inserted;
    }
    check(inserted > 2, "page should hold more than two records");
    page.set_next_page(99);

    auto [right, separator] = page.split(11);

    check(page.size() > 0, "left page should not be empty");
    check(right.size() > 0, "right page should not be empty");
    check(page.size() + right.size() == static_cast<std::size_t>(inserted),
          "split should preserve all records");
    check(page.next_page() == 11, "left next should point to right");
    check(right.prev_page() == 10, "right prev should point to left");
    check(right.next_page() == 99, "right should inherit old next");
    check(!separator.empty(), "separator should be the first right key");
    check(right.find(separator).has_value(), "separator should exist in right");

    const auto left_entries = page.entries();
    const auto right_entries = right.entries();
    check(!left_entries.empty() && !right_entries.empty(),
          "both pages should have entries");
    check(left_entries.back().first < right_entries.front().first,
          "split boundary should be ordered");
    check(right_entries.front().first == separator,
          "separator should equal first right key");
}

}  // namespace archdesign::test
