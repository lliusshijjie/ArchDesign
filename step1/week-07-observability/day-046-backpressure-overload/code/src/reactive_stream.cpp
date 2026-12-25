#include "reactive_stream.hpp"

namespace archdesign {

void ReactiveStream::publish(int item) {
    if (source_done_) return;
    buffer_.push_back(item);
    drain();
}

void ReactiveStream::request(std::size_t n) {
    demand_ += n;
    drain();
}

void ReactiveStream::complete() {
    source_done_ = true;
    drain();
}

void ReactiveStream::drain() {
    while (demand_ > 0 && !buffer_.empty()) {
        delivered_.push_back(buffer_.front());
        buffer_.pop_front();
        --demand_;
    }
    if (source_done_ && buffer_.empty()) {
        completed_ = true;
    }
}

const std::vector<int>& ReactiveStream::delivered() const { return delivered_; }
std::size_t ReactiveStream::pending_demand() const { return demand_; }
std::size_t ReactiveStream::buffered_size() const { return buffer_.size(); }
bool ReactiveStream::completed() const { return completed_; }

}  // namespace archdesign
