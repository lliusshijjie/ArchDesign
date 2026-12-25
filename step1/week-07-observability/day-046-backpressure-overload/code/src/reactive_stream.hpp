// reactive_stream.hpp
//
// 简化版 Reactive Streams demand 协议：下游显式 request(n)，上游绝不超发。

#pragma once

#include <cstddef>
#include <deque>
#include <vector>

namespace archdesign {

class ReactiveStream {
public:
    void publish(int item);
    void request(std::size_t n);
    void complete();

    const std::vector<int>& delivered() const;
    std::size_t pending_demand() const;
    std::size_t buffered_size() const;
    bool completed() const;

private:
    void drain();

    std::deque<int> buffer_;
    std::vector<int> delivered_;
    std::size_t demand_ = 0;
    bool source_done_ = false;
    bool completed_ = false;
};

}  // namespace archdesign
