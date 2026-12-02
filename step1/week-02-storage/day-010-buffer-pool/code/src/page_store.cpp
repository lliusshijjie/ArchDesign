#include "page_store.hpp"

#include <stdexcept>

namespace archdesign {

void MemoryPageStore::read(PageId id, PageData& out) {
    const auto it = pages_.find(id);
    if (it == pages_.end()) {
        out.fill(std::byte{0});
    } else {
        out = it->second;
    }
    ++reads_;
}

void MemoryPageStore::write(PageId id, const PageData& data) {
    pages_[id] = data;
    ++writes_;
}

bool MemoryPageStore::has(PageId id) const {
    return pages_.find(id) != pages_.end();
}

PageData MemoryPageStore::get(PageId id) const {
    const auto it = pages_.find(id);
    if (it == pages_.end()) {
        throw std::out_of_range("page not found");
    }
    return it->second;
}

std::uint64_t MemoryPageStore::reads() const {
    return reads_;
}

std::uint64_t MemoryPageStore::writes() const {
    return writes_;
}

}  // namespace archdesign
