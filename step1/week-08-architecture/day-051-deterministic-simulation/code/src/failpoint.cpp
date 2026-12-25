// failpoint.cpp
//
// Day 51 故障注入注册表实现。

#include "failpoint.hpp"

#include <algorithm>

namespace archdesign {

void FailpointRegistry::enable_once(const std::string& name, FailAction action) {
    auto& e = entries_[name];
    e.mode = Mode::Once;
    e.action = action;
    e.fired = false;
}

void FailpointRegistry::enable_every_n(const std::string& name, int n, FailAction action) {
    auto& e = entries_[name];
    e.mode = Mode::EveryN;
    e.period = std::max(1, n);
    e.action = action;
    e.hits = 0;
    e.fired = false;
}

void FailpointRegistry::enable_always(const std::string& name, FailAction action) {
    auto& e = entries_[name];
    e.mode = Mode::Always;
    e.action = action;
}

void FailpointRegistry::disable(const std::string& name) {
    auto it = entries_.find(name);
    if (it != entries_.end()) {
        it->second.mode = Mode::Disabled;
        it->second.action = FailAction::None;
    }
}

FailAction FailpointRegistry::check(const std::string& name) {
    auto it = entries_.find(name);
    if (it == entries_.end()) {
        return FailAction::None;
    }
    auto& e = it->second;
    ++e.hits;

    switch (e.mode) {
        case Mode::Disabled:
            return FailAction::None;
        case Mode::Once:
            if (!e.fired) {
                e.fired = true;
                ++e.triggers;
                return e.action;
            }
            return FailAction::None;
        case Mode::EveryN:
            if (e.hits % e.period == 0) {
                ++e.triggers;
                return e.action;
            }
            return FailAction::None;
        case Mode::Always:
            ++e.triggers;
            return e.action;
    }
    return FailAction::None;
}

int FailpointRegistry::hit_count(const std::string& name) const {
    auto it = entries_.find(name);
    return it == entries_.end() ? 0 : it->second.hits;
}

int FailpointRegistry::trigger_count(const std::string& name) const {
    auto it = entries_.find(name);
    return it == entries_.end() ? 0 : it->second.triggers;
}

}  // namespace archdesign
