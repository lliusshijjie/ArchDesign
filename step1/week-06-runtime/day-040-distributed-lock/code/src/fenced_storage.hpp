// fenced_storage.hpp
//
// 存储层 fencing token 校验：对比 write_unfenced 与 write_fenced 在 GC 停顿下的安全性。

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>

#include "common.hpp"

namespace archdesign {

class FencedStorage {
public:
    WriteStatus write_fenced(const std::string& resource, const std::string& value,
                             FencingToken token);
    void write_unfenced(const std::string& resource, const std::string& value);
    std::optional<std::string> read(const std::string& resource) const;
    FencingToken last_token(const std::string& resource) const;
    std::uint64_t rejected_count() const;

private:
    std::map<std::string, std::string> data_;
    std::map<std::string, FencingToken> last_tokens_;
    std::uint64_t rejected_count_ = 0;
};

}  // namespace archdesign
