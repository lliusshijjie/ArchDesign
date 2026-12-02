#include "buffer_pool.hpp"

#include <utility>

namespace archdesign {

void BufferPool::insert_old_front(Frame* frame) {
    frame->in_young = false;
    frame->lru_it = old_.insert(old_.begin(), frame);
}

void BufferPool::remove_from_lru(Frame* frame) {
    if (frame->in_young) {
        young_.erase(frame->lru_it);
    } else {
        old_.erase(frame->lru_it);
    }
}

void BufferPool::touch(Frame* frame) {
    remove_from_lru(frame);
    frame->in_young = true;
    frame->lru_it = young_.insert(young_.begin(), frame);

    // young 超预算：把 young 尾部降级到 old 头部（midpoint 附近）。
    while (young_.size() > young_target_ && !young_.empty()) {
        Frame* demoted = young_.back();
        young_.pop_back();
        demoted->in_young = false;
        demoted->lru_it = old_.insert(old_.begin(), demoted);
    }
}

BufferPool::Frame* BufferPool::acquire_frame() {
    if (!free_.empty()) {
        Frame* frame = free_.back();
        free_.pop_back();
        return frame;
    }

    Frame* victim = nullptr;
    for (auto it = old_.rbegin(); it != old_.rend(); ++it) {
        if ((*it)->page.pin_count == 0) {
            victim = *it;
            break;
        }
    }
    if (victim == nullptr) {
        for (auto it = young_.rbegin(); it != young_.rend(); ++it) {
            if ((*it)->page.pin_count == 0) {
                victim = *it;
                break;
            }
        }
    }
    if (victim == nullptr) {
        throw BufferPoolFull("all frames are pinned");
    }

    if (victim->page.dirty) {
        store_.write(victim->page.id, victim->page.data);
        ++stats_.flushes;
    }

    page_table_.erase(victim->page.id);
    remove_from_lru(victim);
    ++stats_.evictions;

    victim->page.id = kInvalidPageId;
    victim->page.pin_count = 0;
    victim->page.dirty = false;
    victim->page.data.fill(std::byte{0});
    return victim;
}

}  // namespace archdesign
