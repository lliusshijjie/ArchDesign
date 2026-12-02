#include "slotted_page.hpp"

#include <cstring>

namespace archdesign {

SlottedPage::Header SlottedPage::read_header() const {
    Header header{};
    std::memcpy(&header, data_.data(), sizeof(header));
    return header;
}

void SlottedPage::store_header(const Header& header) {
    std::memcpy(data_.data(), &header, sizeof(header));
}

std::size_t SlottedPage::slot_address(std::size_t index) const {
    return kPageSize - (index + 1) * sizeof(Slot);
}

SlottedPage::Slot SlottedPage::read_slot(std::size_t index) const {
    Slot slot{};
    std::memcpy(&slot, data_.data() + slot_address(index), sizeof(slot));
    return slot;
}

void SlottedPage::write_slot(std::size_t index, Slot slot) {
    std::memcpy(data_.data() + slot_address(index), &slot, sizeof(slot));
}

void SlottedPage::insert_slot(std::size_t pos, std::uint16_t offset,
                              std::uint16_t length) {
    const std::size_t n = size();
    // slot 数组向低地址增长：把 pos..n-1 依次挪到 pos+1..n。
    for (std::size_t i = n; i > pos; --i) {
        write_slot(i, read_slot(i - 1));
    }
    write_slot(pos, Slot{offset, length});
    auto header = read_header();
    header.n_slots = static_cast<std::uint16_t>(header.n_slots + 1);
    store_header(header);
}

void SlottedPage::erase_slot(std::size_t pos) {
    const std::size_t n = size();
    // 把 pos+1..n-1 依次上移，覆盖 pos。
    for (std::size_t i = pos; i + 1 < n; ++i) {
        write_slot(i, read_slot(i + 1));
    }
}

std::string_view SlottedPage::key_at(std::size_t index) const {
    const Slot slot = read_slot(index);
    std::uint16_t key_size = 0;
    std::memcpy(&key_size, data_.data() + slot.offset, sizeof(key_size));
    return std::string_view(
        reinterpret_cast<const char*>(data_.data() + slot.offset +
                                      sizeof(key_size) +
                                      sizeof(std::uint16_t)),
        key_size);
}

std::string SlottedPage::value_at(std::size_t index) const {
    const Slot slot = read_slot(index);
    std::uint16_t key_size = 0;
    std::uint16_t value_size = 0;
    std::memcpy(&key_size, data_.data() + slot.offset, sizeof(key_size));
    std::memcpy(&value_size,
                data_.data() + slot.offset + sizeof(key_size),
                sizeof(value_size));
    return std::string(
        reinterpret_cast<const char*>(data_.data() + slot.offset +
                                      sizeof(key_size) +
                                      sizeof(value_size) + key_size),
        value_size);
}

void SlottedPage::write_record(std::uint16_t offset, std::string_view key,
                               std::string_view value) {
    const std::uint16_t key_size = static_cast<std::uint16_t>(key.size());
    const std::uint16_t value_size =
        static_cast<std::uint16_t>(value.size());
    std::memcpy(data_.data() + offset, &key_size, sizeof(key_size));
    std::memcpy(data_.data() + offset + sizeof(key_size), &value_size,
                sizeof(value_size));
    std::memcpy(data_.data() + offset + sizeof(key_size) +
                    sizeof(value_size),
                key.data(), key.size());
    std::memcpy(data_.data() + offset + sizeof(key_size) +
                    sizeof(value_size) + key.size(),
                value.data(), value.size());
}

}  // namespace archdesign
