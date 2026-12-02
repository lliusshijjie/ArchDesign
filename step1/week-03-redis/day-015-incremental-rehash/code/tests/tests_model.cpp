#include "test_support.hpp"
#include "incremental_dict.hpp"

#include <map>
#include <random>
#include <string>

namespace archdesign::test {

// 11. 随机操作序列与 std::map 对拍，覆盖扩容、缩容、删除、查找的交错。
void test_model() {
    std::mt19937 rng(20261118U);
    IncrementalDict dict;
    std::map<std::string, std::string> model;

    for (int op = 0; op < 20000; ++op) {
        const int action = static_cast<int>(rng() % 100);
        const std::string key = key_of(static_cast<int>(rng() % 3000));

        if (action < 50) {
            const std::string value = value_of(static_cast<int>(rng() % 3000));
            const bool inserted = dict.insert(key, value);
            const bool expected = model.emplace(key, value).second;
            check(inserted == expected, "insert result must match the model");
            if (expected) {
                check(dict.find(key)->value == value, "inserted value must match");
            } else {
                // 已存在：值不能被覆盖。
                check(dict.find(key)->value == model[key], "duplicate insert must not overwrite");
            }
        } else if (action < 80) {
            const bool erased = dict.erase(key);
            const bool expected = model.erase(key) > 0;
            check(erased == expected, "erase result must match the model");
        } else {
            const auto it = model.find(key);
            const auto* entry = dict.find(key);
            check((it != model.end()) == (entry != nullptr), "membership must match the model");
            if (entry != nullptr) {
                check(entry->value == it->second, "value must match the model");
            }
        }
        check(dict.size() == model.size(), "size must match the model");
        check(dict.count_entries() == model.size(), "used counters must match real entries");

        if (op % 500 == 0) {
            dict.rehash_milliseconds(0);  // 加快切片，混入大表状态
        }
    }

    dict.rehash_milliseconds(1000);
    check(!dict.rehashing(), "the model test must end with a drained table");
    for (const auto& [key, value] : model) {
        const auto* entry = dict.find(key);
        check(entry != nullptr, "every model key must be found");
        check(entry->value == value, "every model value must match");
    }
    check(dict.count_entries() == model.size(), "final entry count");
}

}  // namespace archdesign::test
