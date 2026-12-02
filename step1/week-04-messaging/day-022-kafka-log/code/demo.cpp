// demo.cpp
//
// 分段、稀疏索引、按 offset 读、retention、零拷贝计数。

#include <iomanip>
#include <iostream>
#include <string>

#include "tests/test_support.hpp"
#include "transfer.hpp"

namespace archdesign::test {

void run_demo() {
    LogConfig config;
    config.segment_max_bytes = 240;
    config.index_interval_bytes = 32;
    config.retention_bytes = 400;
    Log log(config);

    for (int i = 0; i < 12; ++i) {
        (void)log.append("order-" + std::to_string(i), std::string(32, 'x'), kEpoch + i);
    }

    std::cout << "== 1. 分段日志 ==\n"
              << "  next_offset=" << log.next_offset() << "，segments=" << log.segment_count()
              << "，bytes=" << log.total_bytes() << "\n";
    for (const auto& segment : log.segments()) {
        std::cout << "  segment [" << segment.base_offset << ", " << segment.next_offset
                  << ") records=" << segment.records << " bytes=" << segment.bytes << "\n";
    }

    std::cout << "\n== 2. 稀疏索引 ==\n";
    OffsetIndex index(32);
    (void)index.append(0, 0);
    (void)index.append(1, 20);
    (void)index.append(2, 40);
    std::cout << "  interval=32B，记录 " << index.size() << " 个索引项：";
    for (const auto& entry : index.entries()) {
        std::cout << "(" << entry.offset << "->" << entry.position << ") ";
    }
    std::cout << "\n  查找 offset=2 先二分到最近的索引项，再向后扫。\n";

    std::cout << "\n== 3. 按 offset 读 ==\n";
    const auto records = log.read(6, 3);
    for (const auto& record : records) {
        std::cout << "  offset=" << record.offset << " key=" << record.key << "\n";
    }

    std::cout << "\n== 4. retention ==\n";
    std::cout << "  log_start_offset=" << log.log_start_offset()
              << "（最老的段已被整段删除）\n";

    std::cout << "\n== 5. 零拷贝计数 ==\n";
    const auto buffered = buffered_send(1 << 20);
    const auto zero = zero_copy_send(1 << 20);
    std::cout << "  1MB: buffered cpu_copies=" << buffered.cpu_data_copies
              << " syscalls=" << buffered.syscalls
              << "；sendfile cpu_copies=" << zero.cpu_data_copies
              << " syscalls=" << zero.syscalls << "\n";
}

}  // namespace archdesign::test
