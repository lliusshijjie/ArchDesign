#include "fenced_storage.hpp"

namespace archdesign {

WriteStatus FencedStorage::write_fenced(const std::string& resource, const std::string& value,
                                        FencingToken token) {
    const FencingToken current = last_token(resource);
    if (token < current) {
        ++rejected_count_;
        return WriteStatus::StaleToken;
    }
    last_tokens_[resource] = token;
    data_[resource] = value;
    return WriteStatus::Ok;
}

void FencedStorage::write_unfenced(const std::string& resource, const std::string& value) {
    data_[resource] = value;
}

std::optional<std::string> FencedStorage::read(const std::string& resource) const {
    auto it = data_.find(resource);
    if (it == data_.end()) return std::nullopt;
    return it->second;
}

FencingToken FencedStorage::last_token(const std::string& resource) const {
    auto it = last_tokens_.find(resource);
    return it == last_tokens_.end() ? 0 : it->second;
}

std::uint64_t FencedStorage::rejected_count() const { return rejected_count_; }

}  // namespace archdesign
