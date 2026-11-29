// tests_stream.cpp
//
// ID 语义、XADD 顺序、XRANGE、XTRIM。

#include "test_support.hpp"

namespace archdesign::test {

void test_id() {
    const auto id = parse_id("1700000000000-42");
    check(id.has_value(), "parse valid ID");
    check(id->ms == 1'700'000'000'000ULL && id->seq == 42, "ID components");
    check(id_to_string(*id) == "1700000000000-42", "ID format");
    check(!parse_id("1").has_value(), "missing dash");
    check(!parse_id("1-").has_value(), "missing seq");
    check(!parse_id("x-1").has_value(), "non-numeric");
    check(Id{1, 2} < Id{1, 3}, "seq ordering");
    check(Id{1, 9} < Id{2, 0}, "ms ordering");
    check(next_id(Id{1, 9}) == Id{1, 10}, "next seq");
    check(next_id(Id{1, UINT64_MAX}) == Id{2, 0}, "seq overflow");
}

void test_xadd_read() {
    Broker broker;
    const Id first = broker.xadd(fields({{"name", "Alice"}}), std::nullopt, 0, kEpoch);
    const Id second = broker.xadd(fields({{"name", "Bob"}}), std::nullopt, 0, kEpoch);
    check(first.ms == static_cast<std::uint64_t>(kEpoch) && first.seq == 0, "first auto ID");
    check(second.ms == first.ms && second.seq == 1, "same ms -> seq increments");

    const Id explicit_id = broker.xadd(fields({{"name", "Carol"}}), Id{first.ms + 1, 5}, 0, kEpoch);
    check(explicit_id == (Id{first.ms + 1, 5}), "explicit ID preserved");

    const auto all = broker.xrange(Id{0, 0}, Id{UINT64_MAX, UINT64_MAX}, 10);
    check(all.size() == 3, "XRANGE returns all");
    check(all[0].fields[0].value == "Alice", "first value");
    check(all[2].id == explicit_id, "last ID");

    const auto tail = broker.xread(first, 10);
    check(tail.size() == 2, "XREAD after first");
    check(tail[0].id == second, "XREAD starts after the given ID");
}

void test_xadd_order() {
    Broker broker;
    const Id first = broker.xadd(fields({{"k", "v"}}), std::nullopt, 0, kEpoch);
    expect_throw([&] { broker.xadd(fields({{"k", "v"}}), Id{0, 0}, 0, kEpoch); }, "0-0",
                 "0-0 is reserved");
    expect_throw([&] { broker.xadd(fields({{"k", "v"}}), first, 0, kEpoch); }, "greater",
                 "equal ID is rejected");
    expect_throw([&] { broker.xadd(fields({{"k", "v"}}), Id{first.ms - 1, 0}, 0, kEpoch); },
                 "greater", "smaller ID is rejected");
}

void test_trim() {
    Broker broker;
    for (int i = 0; i < 5; ++i) {
        broker.xadd(fields({{"i", std::to_string(i)}}), std::nullopt, 0,
                    kEpoch + static_cast<i64>(i));
    }
    check(broker.stream().size() == 5, "five entries");
    check(broker.xtrim_maxlen(3) == 2, "MAXLEN removes two");
    check(broker.stream().size() == 3, "size capped");
    check(broker.stream().first_id() == (Id{static_cast<std::uint64_t>(kEpoch) + 2, 0}),
          "first ID moves forward");

    const std::size_t removed = broker.xtrim_minid(Id{static_cast<std::uint64_t>(kEpoch) + 4, 0});
    check(removed == 2, "MINID removes older entries");
    check(broker.stream().size() == 1, "one entry left");
}

}  // namespace archdesign::test
