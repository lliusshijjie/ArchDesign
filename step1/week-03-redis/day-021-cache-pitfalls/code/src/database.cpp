#include "database.hpp"

#include <chrono>
#include <stdexcept>
#include <thread>
#include <utility>

namespace archdesign {

std::optional<std::string> Database::get(const std::string& key) {
    int latency = 0;
    bool fail = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        ++gets_;
        latency = latency_ms_;
        fail = fail_;
    }
    if (latency > 0) std::this_thread::sleep_for(std::chrono::milliseconds(latency));
    if (fail) throw std::runtime_error("database unavailable");

    std::lock_guard<std::mutex> lock(mu_);
    auto it = data_.find(key);
    if (it == data_.end()) return std::nullopt;
    return it->second;
}

void Database::set(const std::string& key, std::string value) {
    std::lock_guard<std::mutex> lock(mu_);
    data_[key] = std::move(value);
    ++sets_;
}

bool Database::del(const std::string& key) {
    std::lock_guard<std::mutex> lock(mu_);
    const bool removed = data_.erase(key) != 0;
    if (removed) ++deletes_;
    return removed;
}

bool Database::contains(const std::string& key) const {
    std::lock_guard<std::mutex> lock(mu_);
    return data_.count(key) != 0;
}

std::vector<std::string> Database::keys() const {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<std::string> out;
    out.reserve(data_.size());
    for (const auto& [key, value] : data_) {
        (void)value;
        out.push_back(key);
    }
    return out;
}

std::size_t Database::size() const {
    std::lock_guard<std::mutex> lock(mu_);
    return data_.size();
}

void Database::set_latency_ms(int ms) {
    std::lock_guard<std::mutex> lock(mu_);
    latency_ms_ = ms;
}

void Database::set_fail(bool fail) {
    std::lock_guard<std::mutex> lock(mu_);
    fail_ = fail;
}

void Database::reset_stats() {
    std::lock_guard<std::mutex> lock(mu_);
    gets_ = 0;
    sets_ = 0;
    deletes_ = 0;
}

u64 Database::gets() const {
    std::lock_guard<std::mutex> lock(mu_);
    return gets_;
}

u64 Database::sets() const {
    std::lock_guard<std::mutex> lock(mu_);
    return sets_;
}

u64 Database::deletes() const {
    std::lock_guard<std::mutex> lock(mu_);
    return deletes_;
}

}  // namespace archdesign
