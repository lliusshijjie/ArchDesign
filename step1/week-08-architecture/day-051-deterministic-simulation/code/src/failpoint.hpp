// failpoint.hpp
//
// Day 51 可编程故障注入注册表（Failpoint）。

#pragma once

#include <map>
#include <string>

#include "common.hpp"

namespace archdesign {

class FailpointRegistry {
public:
    void enable_once(const std::string& name, FailAction action);
    void enable_every_n(const std::string& name, int n, FailAction action);
    void enable_always(const std::string& name, FailAction action);
    void disable(const std::string& name);

    FailAction check(const std::string& name);
    int hit_count(const std::string& name) const;
    int trigger_count(const std::string& name) const;

private:
    enum class Mode {
        Disabled,
        Once,
        EveryN,
        Always
    };

    struct Entry {
        Mode mode = Mode::Disabled;
        FailAction action = FailAction::None;
        int period = 1;
        int hits = 0;
        int triggers = 0;
        bool fired = false;
    };

    std::map<std::string, Entry> entries_;
};

}  // namespace archdesign
