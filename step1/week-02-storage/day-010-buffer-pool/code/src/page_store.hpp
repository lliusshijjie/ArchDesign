#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace archdesign {

inline constexpr std::size_t kPageSize = 4096;
using PageId = std::uint64_t;
using PageData = std::array<std::byte, kPageSize>;

class PageStore {
public:
    virtual ~PageStore() = default;
    virtual void read(PageId id, PageData& out) = 0;
    virtual void write(PageId id, const PageData& data) = 0;
};

class MemoryPageStore final : public PageStore {
public:
    void read(PageId id, PageData& out) override;

    void write(PageId id, const PageData& data) override;

    [[nodiscard]] bool has(PageId id) const;

    [[nodiscard]] PageData get(PageId id) const;

    [[nodiscard]] std::uint64_t reads() const;

    [[nodiscard]] std::uint64_t writes() const;

private:
    std::unordered_map<PageId, PageData> pages_;
    std::uint64_t reads_ = 0;
    std::uint64_t writes_ = 0;
};

}  // namespace archdesign
