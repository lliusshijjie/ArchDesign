#include "aries.hpp"

#include <sstream>

namespace archdesign {

// ---- 缓冲池 ----

Page& AriesEngine::fetch(PageId page) {
    if (const auto it = frames_.find(page); it != frames_.end()) {
        return it->second;
    }
    evict_if_needed();

    Page loaded;
    if (const auto disk = disk_.find(page); disk != disk_.end()) {
        loaded = disk->second;  // 注意：pageLSN 一起从磁盘加载回来
    }
    const auto [pos, inserted] = frames_.emplace(page, loaded);
    (void)inserted;
    order_.push_back(page);
    return pos->second;
}

void AriesEngine::evict_if_needed() {
    while (frames_.size() >= capacity_ && !order_.empty()) {
        const PageId victim = order_.front();
        order_.erase(order_.begin());
        flush_page(victim);  // steal：可能把未提交的脏页写到磁盘
        frames_.erase(victim);
    }
}

void AriesEngine::flush_page(PageId page) {
    const auto it = frames_.find(page);
    if (it == frames_.end()) {
        return;
    }
    // WAL 规则：日志必须先于数据页落盘。
    flush_log(it->second.page_lsn);

    disk_[page] = it->second;
    dirty_.erase(page);
    rec_lsn_.erase(page);
}

void AriesEngine::flush_all_pages() {
    std::vector<PageId> pages;
    pages.reserve(frames_.size());
    for (const auto& entry : frames_) {
        pages.push_back(entry.first);
    }
    for (const PageId page : pages) {
        flush_page(page);
    }
}

std::string AriesEngine::dump_disk() const {
    std::ostringstream out;
    for (const auto& entry : disk_) {
        std::vector<std::string> values;
        for (std::size_t slot = 0; slot < kPageSlots; ++slot) {
            if (entry.second.slots[slot] != 0) {
                values.push_back("[" + std::to_string(slot) + "]=" +
                                 std::to_string(entry.second.slots[slot]));
            }
        }
        out << "disk page " << entry.first << "  pageLSN=" << entry.second.page_lsn << "  ";
        if (values.empty()) {
            out << "(empty)";
        } else {
            for (std::size_t index = 0; index < values.size(); ++index) {
                out << (index == 0 ? "" : " ") << values[index];
            }
        }
        out << '\n';
    }
    return out.str();
}

}  // namespace archdesign
