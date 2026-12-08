#include "index_file.hpp"

namespace archdesign {

void IndexFile::add(const std::string& key, Offset commitlog_offset) {
    if (key.empty()) return;
    index_[key].push_back(commitlog_offset);
}

std::vector<Offset> IndexFile::lookup(const std::string& key) const {
    auto it = index_.find(key);
    return it == index_.end() ? std::vector<Offset>{} : it->second;
}

std::size_t IndexFile::size() const {
    std::size_t total = 0;
    for (const auto& [key, offsets] : index_) {
        (void)key;
        total += offsets.size();
    }
    return total;
}

void IndexFile::clear() { index_.clear(); }

}  // namespace archdesign
