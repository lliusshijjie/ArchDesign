#include "buffer_pool.hpp"

#include <algorithm>
#include <stdexcept>

namespace archdesign {

BufferPool::BufferPool(PageStore& store,
                       std::size_t capacity,
                       std::size_t old_blocks_percent)
    : store_(store), capacity_(capacity) {
    if (capacity == 0) {
        throw std::invalid_argument("capacity must be > 0");
    }
    if (old_blocks_percent == 0 || old_blocks_percent >= 100) {
        throw std::invalid_argument("old_blocks_percent must be in (0, 100)");
    }

    old_target_ = std::max<std::size_t>(
        1, capacity * old_blocks_percent / 100);
    old_target_ = std::min(old_target_, capacity);
    young_target_ = capacity - old_target_;

    frames_.reserve(capacity);
    for (std::size_t i = 0; i < capacity; ++i) {
        frames_.push_back(std::make_unique<Frame>());
        free_.push_back(frames_.back().get());
    }
}

BufferPool::Page* BufferPool::fetch(PageId id) {
    auto found = page_table_.find(id);
    if (found != page_table_.end()) {
        ++stats_.hits;
        Frame* frame = found->second;
        ++frame->page.pin_count;
        touch(frame);
        return &frame->page;
    }

    ++stats_.misses;
    Frame* frame = acquire_frame();
    try {
        store_.read(id, frame->page.data);
    } catch (...) {
        free_.push_back(frame);
        throw;
    }

    frame->page.id = id;
    frame->page.pin_count = 1;
    frame->page.dirty = false;
    page_table_[id] = frame;
    insert_old_front(frame);
    return &frame->page;
}

void BufferPool::unpin(PageId id, bool dirty) {
    Frame* frame = find_frame(id);
    if (frame->page.pin_count == 0) {
        throw std::logic_error("unpin without pin");
    }
    --frame->page.pin_count;
    frame->page.dirty = frame->page.dirty || dirty;
}

bool BufferPool::flush_page(PageId id) {
    Frame* frame = find_frame(id);
    if (!frame->page.dirty) {
        return false;
    }
    store_.write(id, frame->page.data);
    frame->page.dirty = false;
    ++stats_.flushes;
    return true;
}

void BufferPool::flush_all() {
    for (auto& frame : frames_) {
        if (frame->page.id == kInvalidPageId || !frame->page.dirty) {
            continue;
        }
        store_.write(frame->page.id, frame->page.data);
        frame->page.dirty = false;
        ++stats_.flushes;
    }
}

bool BufferPool::contains(PageId id) const {
    return page_table_.find(id) != page_table_.end();
}

std::size_t BufferPool::pin_count(PageId id) const {
    return find_frame(id)->page.pin_count;
}

bool BufferPool::dirty(PageId id) const {
    return find_frame(id)->page.dirty;
}

BufferPool::Stats BufferPool::stats() const {
    Stats result = stats_;
    result.resident = page_table_.size();
    result.young = young_.size();
    result.old = old_.size();
    return result;
}

std::size_t BufferPool::capacity() const noexcept {
    return capacity_;
}

BufferPool::Frame* BufferPool::find_frame(PageId id) const {
    const auto it = page_table_.find(id);
    if (it == page_table_.end()) {
        throw std::out_of_range("page is not resident");
    }
    return it->second;
}

}  // namespace archdesign
