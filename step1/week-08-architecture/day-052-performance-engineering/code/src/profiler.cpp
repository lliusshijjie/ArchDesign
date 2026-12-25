// profiler.cpp
//
// Day 52 采样剖析器实现。

#include "profiler.hpp"

#include <algorithm>
#include <set>
#include <sstream>

namespace archdesign {

void SampleProfiler::record_stack(const std::vector<std::string>& frames, std::uint64_t count) {
    if (frames.empty() || count == 0) {
        return;
    }
    std::string key;
    std::set<std::string> seen;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        if (i > 0) key.push_back(';');
        key += frames[i];
        if (seen.insert(frames[i]).second) {
            inclusive_[frames[i]] += count;
        }
    }
    folded_[key] += count;
    self_[frames.back()] += count;
    total_samples_ += count;
}

std::uint64_t SampleProfiler::self_samples(const std::string& frame) const {
    auto it = self_.find(frame);
    return it == self_.end() ? 0 : it->second;
}

std::uint64_t SampleProfiler::inclusive_samples(const std::string& frame) const {
    auto it = inclusive_.find(frame);
    return it == inclusive_.end() ? 0 : it->second;
}

std::vector<std::pair<std::string, std::uint64_t>> SampleProfiler::top_self(std::size_t k) const {
    std::vector<std::pair<std::string, std::uint64_t>> out(self_.begin(), self_.end());
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        if (a.second != b.second) return a.second > b.second;
        return a.first < b.first;
    });
    if (out.size() > k) {
        out.resize(k);
    }
    return out;
}

std::string SampleProfiler::export_folded_stacks() const {
    std::ostringstream oss;
    for (const auto& [stack, cnt] : folded_) {
        oss << stack << " " << cnt << "\n";
    }
    return oss.str();
}

}  // namespace archdesign
