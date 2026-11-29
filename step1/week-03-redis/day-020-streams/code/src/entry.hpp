// entry.hpp
//
// 一条 Stream 记录：ID + 字段列表。字段保持插入顺序，
// 和 XADD key ID field value [field value ...] 的语义一致。

#pragma once

#include <string>
#include <vector>

#include "id.hpp"

namespace archdesign {

struct Field {
    std::string name;
    std::string value;
};

struct Entry {
    Id id;
    std::vector<Field> fields;
};

}  // namespace archdesign
