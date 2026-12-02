#include "slotted_page.hpp"

#include <stdexcept>
#include <utility>

namespace archdesign {

SlottedPage::SlottedPage(std::uint64_t page_id,
                         std::uint16_t level) {
    Header header{};
    header.magic = kMagic;
    header.page_type = kLeafPage;
    header.level = level;
    header.n_slots = 0;
    header.free_offset = static_cast<std::uint16_t>(sizeof(Header));
    header.free_space =
        static_cast<std::uint16_t>(kPageSize - sizeof(Header));
    header.fragmentation = 0;
    header.page_id = page_id;
    header.next_page = kInvalidPage;
    header.prev_page = kInvalidPage;
    header.lsn = 0;
    // store_header(header);
    data_.fill(std::byte{0});
    store_header(header);
}

std::uint64_t SlottedPage::page_id() const {
    return read_header().page_id;
}

std::uint64_t SlottedPage::next_page() const {
    return read_header().next_page;
}

std::uint64_t SlottedPage::prev_page() const {
    return read_header().prev_page;
}

void SlottedPage::set_next_page(std::uint64_t id) {
    auto header = read_header();
    header.next_page = id;
    store_header(header);
}

void SlottedPage::set_prev_page(std::uint64_t id) {
    auto header = read_header();
    header.prev_page = id;
    store_header(header);
}

std::size_t SlottedPage::size() const {
    return read_header().n_slots;
}

std::size_t SlottedPage::free_space() const {
    return read_header().free_space;
}

std::size_t SlottedPage::fragmentation() const {
    return read_header().fragmentation;
}

bool SlottedPage::insert(std::string_view key, std::string_view value) {
    if (key.size() > kMaxKey || value.size() > kMaxValue) {
        return false;
    }
    const std::uint32_t record_size =
        static_cast<std::uint32_t>(sizeof(std::uint16_t) * 2 +
                                   key.size() + value.size());
    const std::size_t pos = lower_bound(key);
    if (pos < size() && key_at(pos) == key) {
        return false;  // B+ 树叶子 key 唯一（简化；真实索引可带 row id）
    }

    auto header = read_header();
    if (header.free_space < record_size + sizeof(Slot)) {
        return false;
    }
    if (static_cast<std::size_t>(header.free_offset) + record_size >
        slot_address(header.n_slots)) {
        return false;  // 防御：记录区与 slot 区重叠
    }

    const std::uint16_t offset = header.free_offset;
    write_record(offset, key, value);
    insert_slot(pos, offset, static_cast<std::uint16_t>(record_size));

    header = read_header();
    header.free_offset =
        static_cast<std::uint16_t>(offset + record_size);
    header.free_space = static_cast<std::uint16_t>(
        header.free_space - record_size - sizeof(Slot));
    store_header(header);
    return true;
}

bool SlottedPage::erase(std::string_view key) {
    const std::size_t pos = lower_bound(key);
    if (pos >= size() || key_at(pos) != key) {
        return false;
    }

    auto header = read_header();
    const Slot slot = read_slot(pos);
    erase_slot(pos);
    header = read_header();
    header.n_slots = static_cast<std::uint16_t>(header.n_slots - 1);
    header.free_space =
        static_cast<std::uint16_t>(header.free_space + sizeof(Slot));
    // 记录数据成为洞；slot 目录的 4 B 被回收，记录区不立即移动。
    header.fragmentation =
        static_cast<std::uint16_t>(header.fragmentation + slot.length);
    store_header(header);
    return true;
}

std::optional<std::string> SlottedPage::find(std::string_view key) const {
    const std::size_t pos = lower_bound(key);
    if (pos >= size() || key_at(pos) != key) {
        return std::nullopt;
    }
    return value_at(pos);
}

std::vector<std::pair<std::string, std::string>> SlottedPage::entries() const {
    std::vector<std::pair<std::string, std::string>> result;
    result.reserve(size());
    for (std::size_t i = 0; i < size(); ++i) {
        result.emplace_back(std::string(key_at(i)), value_at(i));
    }
    return result;
}

void SlottedPage::compact() {
    const auto all = entries();
    const auto old_header = read_header();
    const std::uint64_t next = old_header.next_page;
    const std::uint64_t prev = old_header.prev_page;
    const std::uint64_t id = old_header.page_id;
    const std::uint64_t lsn = old_header.lsn;

    SlottedPage rebuilt(id, old_header.level);
    rebuilt.set_next_page(next);
    rebuilt.set_prev_page(prev);
    auto header = rebuilt.read_header();
    header.lsn = lsn;
    rebuilt.store_header(header);

    for (const auto& [key, value] : all) {
        if (!rebuilt.insert(key, value)) {
            throw std::runtime_error("compact failed: entries do not fit");
        }
    }
    *this = std::move(rebuilt);
}

std::pair<SlottedPage, std::string> SlottedPage::split(std::uint64_t new_page_id) {
    auto all = entries();
    if (all.size() < 2) {
        throw std::logic_error("cannot split page with < 2 records");
    }
    const std::size_t mid = all.size() / 2;
    const std::string separator = all[mid].first;
    const auto old_header = read_header();

    SlottedPage left(old_header.page_id, old_header.level);
    left.set_prev_page(old_header.prev_page);
    left.set_next_page(new_page_id);
    for (std::size_t i = 0; i < mid; ++i) {
        if (!left.insert(all[i].first, all[i].second)) {
            throw std::runtime_error("left split page overflow");
        }
    }

    SlottedPage right(new_page_id, old_header.level);
    right.set_prev_page(old_header.page_id);
    right.set_next_page(old_header.next_page);
    for (std::size_t i = mid; i < all.size(); ++i) {
        if (!right.insert(all[i].first, all[i].second)) {
            throw std::runtime_error("right split page overflow");
        }
    }

    *this = std::move(left);
    return {std::move(right), separator};
}

const SlottedPage::Bytes& SlottedPage::bytes() const noexcept {
    return data_;
}

SlottedPage SlottedPage::from_bytes(const Bytes& bytes) {
    SlottedPage page;
    page.data_ = bytes;
    const auto header = page.read_header();
    if (header.magic != kMagic || header.page_type != kLeafPage) {
        throw std::runtime_error("invalid slotted page");
    }
    if (header.n_slots > kMaxSlots ||
        header.free_offset < sizeof(Header) ||
        header.free_offset > kPageSize) {
        throw std::runtime_error("corrupt slotted page header");
    }
    return page;
}

std::uint16_t SlottedPage::level() const {
    return read_header().level;
}

std::size_t SlottedPage::lower_bound(std::string_view key) const {
    std::size_t lo = 0;
    std::size_t hi = size();
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        if (key_at(mid) < key) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

}  // namespace archdesign
