#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"append_offsets", test_append_offsets},
        {"segment_roll", test_segment_roll},
        {"index_sparse", test_index_sparse},
        {"index_lookup", test_index_lookup},
        {"read_basic", test_read_basic},
        {"read_across_segments", test_read_across_segments},
        {"read_limits", test_read_limits},
        {"truncate", test_truncate},
        {"retention", test_retention},
        {"empty_log", test_empty_log},
        {"index_large", test_index_large},
        {"zero_copy", test_zero_copy},
        {"buffered_copy", test_buffered_copy},
        {"segment_info", test_segment_info},
    };
    return cases;
}

}  // namespace archdesign::test
