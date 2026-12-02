// tests_log.cpp
//
// offset 分配、segment 滚动、稀疏索引、跨段读、截断、retention、零拷贝计数。

#include <string>
#include <vector>

#include "test_support.hpp"
#include "transfer.hpp"

namespace archdesign::test {

namespace {

std::string value(int i, std::size_t size = 16) {
    std::string out = "v" + std::to_string(i);
    while (out.size() < size) out.push_back('x');
    return out;
}

LogConfig small_segments() {
    LogConfig config;
    config.segment_max_bytes = 120;
    config.index_interval_bytes = 32;
    return config;
}

}  // namespace

void test_append_offsets() {
    Log log;
    check(log.append("k0", value(0), kEpoch) == 0, "first offset");
    check(log.append("k1", value(1), kEpoch) == 1, "second offset");
    check(log.append("k2", value(2), kEpoch) == 2, "third offset");
    check(log.next_offset() == 3, "next offset");
    check(log.log_start_offset() == 0, "log start");
}

void test_segment_roll() {
    Log log(small_segments());
    for (int i = 0; i < 8; ++i) (void)log.append("k" + std::to_string(i), value(i, 40), kEpoch);
    check(log.segment_count() > 1, "segments roll");
    const auto segments = log.segments();
    check(segments.front().base_offset == 0, "first base");
    for (std::size_t i = 1; i < segments.size(); ++i) {
        check(segments[i].base_offset == segments[i - 1].next_offset, "contiguous segments");
    }
}

void test_index_sparse() {
    OffsetIndex index(100);
    check(index.append(0, 0), "first index entry");
    check(!index.append(1, 20), "below interval");
    check(index.append(2, 100), "at interval");
    check(!index.append(3, 150), "below interval again");
    check(index.size() == 2, "sparse index size");
}

void test_index_lookup() {
    OffsetIndex index(10);
    for (Offset i = 0; i < 100; ++i) (void)index.append(i, static_cast<u64>(i * 10));
    const auto hit = index.lookup(53);
    check(hit.has_value() && hit->offset <= 53, "floor lookup");
    check(hit->offset == 53, "with interval 1 entry per offset");
    const auto before = index.lookup(-1);
    check(!before.has_value(), "before first entry");
    check(index.lookup(1000)->offset == 99, "past last entry returns last");
}

void test_read_basic() {
    Log log;
    for (int i = 0; i < 5; ++i) (void)log.append("k" + std::to_string(i), value(i), kEpoch + i);
    const auto records = log.read(1, 10);
    check(records.size() == 4, "read four");
    check(records[0].offset == 1, "starts at requested offset");
    check(records[0].key == "k1", "key preserved");
    check(records[3].offset == 4, "ends at last");
}

void test_read_across_segments() {
    Log log(small_segments());
    for (int i = 0; i < 12; ++i) (void)log.append("k" + std::to_string(i), value(i, 32), kEpoch);
    const auto records = log.read(3, 100);
    check(records.size() == 9, "reads across segment boundary");
    for (std::size_t i = 0; i < records.size(); ++i) {
        check(records[i].offset == static_cast<Offset>(3 + i), "offsets stay ordered");
    }
}

void test_read_limits() {
    Log log;
    for (int i = 0; i < 5; ++i) (void)log.append("k" + std::to_string(i), value(i, 24), kEpoch);
    const auto one = log.read(0, 2);
    check(one.size() == 2, "max_records");
    const auto bytes = log.read(0, 10, 50);
    check(bytes.size() == 1, "max_bytes returns at least one record");

    Log multi(small_segments());
    for (int i = 0; i < 10; ++i) (void)multi.append("k" + std::to_string(i), value(i, 24), kEpoch);
    const auto bounded = multi.read(0, 100, 200);
    check(bounded.size() == 4, "max_bytes budget spans segments");
}

void test_truncate() {
    Log log;
    for (int i = 0; i < 10; ++i) (void)log.append("k" + std::to_string(i), value(i), kEpoch);
    check(log.truncate(5), "truncate succeeds");
    check(log.next_offset() == 5, "next offset rewinds");
    check(log.read(5, 10).empty(), "records after truncate gone");
    check(log.append("new", value(99), kEpoch) == 5, "offset reused after truncate");
}

void test_retention() {
    LogConfig config = small_segments();
    config.retention_bytes = 180;
    Log log(config);
    for (int i = 0; i < 30; ++i) (void)log.append("k" + std::to_string(i), value(i, 32), kEpoch);
    check(log.segment_count() >= 1, "retention keeps at least the active segment");
    check(log.total_bytes() <= 180, "retention bounds total bytes");
    check(log.log_start_offset() > 0, "old segments deleted");
}

void test_empty_log() {
    Log log;
    check(log.next_offset() == 0, "empty next offset");
    check(log.log_start_offset() == 0, "empty start offset");
    check(log.segment_count() == 0, "no segments");
    check(log.read(0, 10).empty(), "empty read");
}

void test_index_large() {
    OffsetIndex index(1);
    for (Offset i = 0; i < 10000; ++i) (void)index.append(i, static_cast<u64>(i));
    check(index.size() == 10000, "large index");
    for (Offset target : {0, 1, 5000, 9999}) {
        const auto entry = index.lookup(target);
        check(entry.has_value() && entry->offset == target, "binary lookup");
    }
}

void test_zero_copy() {
    const TransferStats stats = zero_copy_send(1 << 20);
    check(stats.bytes == (1U << 20), "bytes");
    check(stats.cpu_data_copies == 0, "sendfile avoids user copies");
    check(stats.dma_copies == 2, "DMA copies still exist");
    check(stats.syscalls == 1, "one transferTo call");
}

void test_buffered_copy() {
    const TransferStats stats = buffered_send(1 << 20);
    check(stats.cpu_data_copies == 2, "read+write copies twice");
    check(stats.syscalls == 2, "two syscalls");
}

void test_segment_info() {
    Log log(small_segments());
    for (int i = 0; i < 10; ++i) (void)log.append("k" + std::to_string(i), value(i, 40), kEpoch);
    const auto infos = log.segments();
    std::size_t records = 0;
    u64 bytes = 0;
    for (const auto& info : infos) {
        records += info.records;
        bytes += info.bytes;
    }
    check(records == 10, "all records accounted");
    check(bytes == log.total_bytes(), "all bytes accounted");
}

}  // namespace archdesign::test
