#include "keyed_state_backend.hpp"

#include <stdexcept>

void KeyedStateBackend::setCurrentKey(const std::string& key)
{
    current_key_ = key;
}

const std::string& KeyedStateBackend::currentKey() const
{
    return current_key_;
}

std::string KeyedStateBackend::scopedKey(const std::string& state_name) const
{
    if (current_key_.empty()) {
        throw std::logic_error("current key is not set");
    }
    return current_key_ + "\x1f" + state_name;
}

int64_t KeyedStateBackend::getInt64(const std::string& state_name, int64_t default_value) const
{
    const auto it = value_state_.find(scopedKey(state_name));
    return (it == value_state_.end()) ? default_value : it->second;
}

void KeyedStateBackend::updateInt64(const std::string& state_name, int64_t value)
{
    value_state_[scopedKey(state_name)] = value;
}

void KeyedStateBackend::clearValue(const std::string& state_name)
{
    value_state_.erase(scopedKey(state_name));
}

void KeyedStateBackend::addToList(const std::string& state_name, int64_t value)
{
    list_state_[scopedKey(state_name)].push_back(value);
}

std::vector<int64_t> KeyedStateBackend::getList(const std::string& state_name) const
{
    const auto it = list_state_.find(scopedKey(state_name));
    return (it == list_state_.end()) ? std::vector<int64_t>{} : it->second;
}

void KeyedStateBackend::clearList(const std::string& state_name)
{
    list_state_.erase(scopedKey(state_name));
}

BackendSnapshot KeyedStateBackend::snapshot() const
{
    return BackendSnapshot{value_state_, list_state_};
}

void KeyedStateBackend::restore(const BackendSnapshot& snap)
{
    value_state_ = snap.value_state;
    list_state_ = snap.list_state;
}
