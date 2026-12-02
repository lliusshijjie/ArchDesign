// slotted_page.hpp
//
// Day 11 的教学实现：B+ 树叶子页的物理布局（slotted page）。
//
// 页面布局（4 KiB）：
//
//   +----------------------------+ 0
//   | Header                     |
//   +----------------------------+ free_offset
//   | record 0 | record 1 | ...  |  （记录向高地址增长）
//   |          free space        |
//   +----------------------------+ slot area
//   | slot n-1 | ... | slot 1 | slot 0 |  （slot 从页尾向低地址增长）
//   +----------------------------+ 4096
//
//   slot 按 key 排序，记录本身不要求物理有序。
//   record: key_len(2) + value_len(2) + key + value
//   slot:   offset(2) + length(2)
//
// 省略：页校验和、压缩、页级 latch、B+ 树父节点/内部页、
// 崩溃恢复、free list、页分裂后的父节点更新。

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace archdesign {

class SlottedPage {
public:
    static constexpr std::size_t kPageSize = 4096;
    static constexpr std::uint32_t kMagic = 0x31504742u;  // "BGP1"
    static constexpr std::uint16_t kLeafPage = 1;

    using Bytes = std::array<std::byte, kPageSize>;

    explicit SlottedPage(std::uint64_t page_id = 0,
                         std::uint16_t level = 0);

    [[nodiscard]] std::uint64_t page_id() const;

    [[nodiscard]] std::uint64_t next_page() const;

    [[nodiscard]] std::uint64_t prev_page() const;

    void set_next_page(std::uint64_t id);

    void set_prev_page(std::uint64_t id);

    [[nodiscard]] std::size_t size() const;

    [[nodiscard]] std::size_t free_space() const;

    [[nodiscard]] std::size_t fragmentation() const;

    // 插入唯一 key。空间不足/重复 key 返回 false。
    bool insert(std::string_view key, std::string_view value);

    bool erase(std::string_view key);

    [[nodiscard]] std::optional<std::string> find(std::string_view key) const;

    // 按 slot 顺序返回所有记录（slot 已按 key 排序）。
    [[nodiscard]] std::vector<std::pair<std::string, std::string>> entries() const;

    // 回收删除留下的洞，把记录重新紧凑排列。
    void compact();

    // 把一个满页从中间分裂；this 保留左半页，返回右半页和 separator key。
    std::pair<SlottedPage, std::string> split(std::uint64_t new_page_id);

    [[nodiscard]] const Bytes& bytes() const noexcept;

    static SlottedPage from_bytes(const Bytes& bytes);

    [[nodiscard]] std::uint16_t level() const;

private:
    static constexpr std::uint64_t kInvalidPage =
        static_cast<std::uint64_t>(-1);
    static constexpr std::size_t kMaxSlots =
        (kPageSize - sizeof(std::uint32_t)) / sizeof(std::uint16_t) / 2;
    static constexpr std::size_t kMaxKey = 512;
    static constexpr std::size_t kMaxValue = 2048;

    struct Header {
        std::uint32_t magic;
        std::uint16_t page_type;
        std::uint16_t level;
        std::uint16_t n_slots;
        std::uint16_t free_offset;
        std::uint16_t free_space;
        std::uint16_t fragmentation;
        std::uint64_t page_id;
        std::uint64_t next_page;
        std::uint64_t prev_page;
        std::uint64_t lsn;
    };

    struct Slot {
        std::uint16_t offset;
        std::uint16_t length;
    };

    static_assert(sizeof(Header) <= 64);
    static_assert(sizeof(Slot) == 4);

    Header read_header() const;

    void store_header(const Header& header);

    std::size_t slot_address(std::size_t index) const;

    Slot read_slot(std::size_t index) const;

    void write_slot(std::size_t index, Slot slot);

    void insert_slot(std::size_t pos, std::uint16_t offset,
                     std::uint16_t length);

    void erase_slot(std::size_t pos);

    std::string_view key_at(std::size_t index) const;

    std::string value_at(std::size_t index) const;

    void write_record(std::uint16_t offset, std::string_view key,
                      std::string_view value);

    std::size_t lower_bound(std::string_view key) const;

    Bytes data_{};
};

} // namespace archdesign
