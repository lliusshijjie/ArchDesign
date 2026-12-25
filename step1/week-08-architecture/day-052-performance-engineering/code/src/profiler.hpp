// profiler.hpp
//
// Day 52 采样剖析器与火焰图折叠栈导出。

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace archdesign {

class SampleProfiler {
public:
    void record_stack(const std::vector<std::string>& frames, std::uint64_t count = 1);

    std::uint64_t self_samples(const std::string& frame) const;
    std::uint64_t inclusive_samples(const std::string& frame) const;
    std::uint64_t total_samples() const { return total_samples_; }

    std::vector<std::pair<std::string, std::uint64_t>> top_self(std::size_t k) const;
    std::string export_folded_stacks() const;

private:
    std::map<std::string, std::uint64_t> folded_;
    std::map<std::string, std::uint64_t> self_;
    std::map<std::string, std::uint64_t> inclusive_;
    std::uint64_t total_samples_ = 0;
};

}  // namespace archdesign
