#include "test_support.hpp"

namespace archdesign::test {

void test_insert_find_scan();
void test_delete_and_compact();
void test_serialize_roundtrip();
void test_split();
void test_variable_length_records();

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> tests = {
        {"insert_find_scan", test_insert_find_scan},
        {"delete_and_compact", test_delete_and_compact},
        {"serialize_roundtrip", test_serialize_roundtrip},
        {"split", test_split},
        {"variable_length_records", test_variable_length_records},
    };
    return tests;
}

}  // namespace archdesign::test
