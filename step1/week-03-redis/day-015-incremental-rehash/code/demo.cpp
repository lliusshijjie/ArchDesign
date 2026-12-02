#include "incremental_dict.hpp"
#include "tests/test_support.hpp"

#include <cstddef>
#include <iostream>
#include <string>

namespace archdesign::test {

namespace {

void print_table(const IncrementalDict& dict, int table) {
    const auto keys = dict.bucket_keys(table);
    std::cout << "  table " << table << ": slots=" << keys.size()
              << " used=" << dict.used(table) << '\n';
    for (std::size_t i = 0; i < keys.size(); ++i) {
        std::cout << "    [" << i << "]";
        for (const auto& key : keys[i]) {
            std::cout << ' ' << key;
        }
        std::cout << '\n';
    }
}

}  // namespace

void run_trace() {
    IncrementalDict dict;
    for (int i = 0; i < 5; ++i) {
        dict.insert(key_of(i), value_of(i));
    }

    std::cout << "== 5 次 SET 之后：旧表 4 桶，新表 8 桶，rehash 刚开头 ==\n";
    print_table(dict, 0);
    print_table(dict, 1);
    std::cout << "  rehash_index=" << dict.rehash_index()
              << "（旧表里下一个待搬的桶号）\n\n";

    std::cout << "== 每次 GET 顺手搬一个桶 ==\n";
    for (int i = 0; i < 8; ++i) {
        const std::string key = key_of(i % 5);
        const bool hit = dict.find(key) != nullptr;
        const auto stats = dict.stats();
        std::cout << "GET " << key << (hit ? " 命中" : " 未命中")
                  << " -> rehash_index=" << stats.rehash_index
                  << " 搬走桶=" << dict.last_moved_bucket()
                  << " 条目=" << dict.last_moved_entries()
                  << " table0 used=" << stats.used[0]
                  << " table1 used=" << stats.used[1] << '\n';
        if (!dict.rehashing()) {
            std::cout << "  rehash 完成：旧表被释放，table1 升格为 table0\n";
            break;
        }
    }

    std::cout << "\n== 收尾 ==\n";
    print_table(dict, 0);
    const auto stats = dict.stats();
    std::cout << "  buckets moved=" << stats.buckets_moved
              << " entries moved=" << stats.entries_moved
              << " empty buckets skipped=" << stats.empty_buckets_skipped
              << " max buckets/step=" << stats.max_buckets_per_step << '\n';
}

}  // namespace archdesign::test
