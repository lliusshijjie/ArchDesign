// config_store.hpp
//
// Day 55 版本化线程安全配置存储（强类型读取、校验钩子与键监听）。

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace archdesign {

using ConfigPatch = std::map<std::string, std::string>;
using ConfigStoreValidator = std::function<bool(const ConfigPatch&, std::string&)>;
using ConfigWatchCallback = std::function<void(const std::string& key, const std::string& new_val)>;

class ConfigStore {
public:
    void set_validator(ConfigStoreValidator validator);
    void watch(const std::string& key, ConfigWatchCallback cb);

    bool update(const ConfigPatch& patch, std::string* err_out = nullptr);

    std::string get_string(const std::string& key, const std::string& fallback = "") const;
    int get_int(const std::string& key, int fallback = 0) const;
    bool get_bool(const std::string& key, bool fallback = false) const;

    std::uint64_t version() const;
    ConfigPatch snapshot() const;

private:
    mutable std::mutex mu_;
    std::uint64_t version_ = 0;
    ConfigPatch values_;
    ConfigStoreValidator validator_;
    std::map<std::string, std::vector<ConfigWatchCallback>> watchers_;
};

}  // namespace archdesign
