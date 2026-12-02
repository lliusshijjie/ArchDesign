// main.cpp
//
// 工作坊 A：存储引擎压测与崩溃恢复。
//
// 这个程序不是“跑一遍看看”，而是把结论做成可断言的东西：
//   1. 场景矩阵：在每一个顺序边界上注入崩溃，重新打开，检查不变量；
//   2. 不变量：确认过的写入必须还在（acked ⊆ recovered）、没有幽灵键、
//      没有错误的值、没有已删除的键复活；
//   3. 预期失败：故意关掉 fsync / 提前截断 WAL，验证“丢多少”，
//      以及恢复后能不能继续正常工作；
//   4. 基准：写放大、fsync 对 p99 的影响、恢复时间随数据量增长。
//
// 输出的表格就是报告里“实验记录”一节的原始数据。

#include "tests/recovery_scenarios.hpp"
#include "tests/test_support.hpp"

#include <chrono>
#include <cstddef>
#include <exception>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

int main() {
    using namespace arch::test;

    std::cout << "工作坊 A · 存储引擎压测与崩溃恢复\n";
    std::cout << "编译环境: C++20 / " << (sizeof(void*) * 8) << "-bit\n";

    const auto program_start = std::chrono::steady_clock::now();
    const auto specs = build_scenarios();

    std::vector<Result> results;
    results.reserve(specs.size());
    for (const auto& spec : specs) {
        try {
            results.push_back(execute(spec));
        } catch (const std::exception& error) {
            Result result;
            result.id = spec.id;
            result.name = spec.name;
            result.passed = false;
            result.note = std::string("harness threw: ") + error.what();
            results.push_back(std::move(result));
        }
    }

    std::string current_group;
    std::size_t failed = 0;
    std::size_t strict_total = 0;
    std::size_t strict_failed = 0;
    std::size_t demos = 0;
    for (std::size_t index = 0; index < results.size(); ++index) {
        const auto& spec = specs[index];
        const auto& result = results[index];
        if (spec.group != current_group) {
            current_group = spec.group;
            print_group(current_group);
        }
        print_result(result);

        if (!result.passed) {
            ++failed;
        }
        if (spec.strict) {
            ++strict_total;
            if (!result.passed) {
                ++strict_failed;
            }
        }
        if (!spec.strict || spec.expect_corruption) {
            ++demos;
        }
    }

    std::cout << "\n== 基准 ==\n";
    const bool bench_amp_ok = bench_write_amplification();
    const bool bench_latency_ok = bench_latency();
    const bool bench_recovery_ok = bench_recovery();

    std::cout << "\n== 汇总 ==\n";
    std::cout << "场景数: " << results.size() << "（其中严格不变量场景 " << strict_total
              << "，预期失败/降级演示 " << demos << "）\n";
    std::cout << "严格不变量断言失败: " << strict_failed << " / " << strict_total << '\n';
    std::cout << "场景失败: " << failed << " / " << results.size() << '\n';
    std::cout << "基准自检: 写放大 " << (bench_amp_ok ? "OK" : "FAILED") << " / 延迟 "
              << (bench_latency_ok ? "OK" : "FAILED") << " / 恢复 "
              << (bench_recovery_ok ? "OK" : "FAILED") << '\n';
    std::cout << "总耗时: " << format_ms(ms_since(program_start)) << " ms\n";

    if (failed != 0 || !bench_amp_ok || !bench_latency_ok || !bench_recovery_ok) {
        std::cout << "\nFAILED\n";
        return 1;
    }
    std::cout << "\nAll " << results.size() << " scenarios passed.\n";
    return 0;
}
