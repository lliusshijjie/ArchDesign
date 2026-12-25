// catalog.hpp
//
// Day 56 全 8 周 48 张核心模式卡片目录。

#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "common.hpp"

namespace archdesign {

class PatternCatalog {
public:
    PatternCatalog();

    const std::vector<PatternCard>& all() const { return cards_; }
    std::size_t size() const { return cards_.size(); }
    const PatternCard* find(const std::string& id) const;

    std::vector<const PatternCard*> search_by_tag(const std::string& tag) const;
    std::vector<const PatternCard*> search_by_category(Category category) const;
    std::vector<const PatternCard*> search_by_week(int week) const;

    std::map<std::string, std::vector<std::string>> canonical_families() const;

private:
    std::vector<PatternCard> cards_;
    std::map<std::string, std::size_t> index_;
};

}  // namespace archdesign
