#pragma once

#include "state_types.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

class KeyedStateBackend {
public:
    void setCurrentKey(const std::string& key);
    const std::string& currentKey() const;

    int64_t getInt64(const std::string& state_name, int64_t default_value = 0) const;
    void updateInt64(const std::string& state_name, int64_t value);
    void clearValue(const std::string& state_name);

    void addToList(const std::string& state_name, int64_t value);
    std::vector<int64_t> getList(const std::string& state_name) const;
    void clearList(const std::string& state_name);

    BackendSnapshot snapshot() const;
    void restore(const BackendSnapshot& snap);

private:
    std::string scopedKey(const std::string& state_name) const;

    std::string current_key_;
    std::map<std::string, int64_t> value_state_;
    std::map<std::string, std::vector<int64_t>> list_state_;
};
