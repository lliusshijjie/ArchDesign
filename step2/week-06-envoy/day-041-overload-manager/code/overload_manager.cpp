#include "overload_manager.hpp"

#include <algorithm>

void OverloadManager::addTrigger(ActionTriggerConfig trigger)
{
    active_actions_.try_emplace(trigger.action, false);
    triggers_.push_back(trigger);
}

void OverloadManager::updatePressure(double pressure)
{
    pressure_ = std::clamp(pressure, 0.0, 1.0);
    for (const auto& t : triggers_) {
        bool& active = active_actions_[t.action];
        if (!active && pressure_ >= t.activate_threshold) {
            active = true;
        } else if (active && pressure_ <= t.recover_threshold) {
            active = false;
        }
    }
}

bool OverloadManager::isActionActive(OverloadAction action) const
{
    auto it = active_actions_.find(action);
    return (it != active_actions_.end()) && it->second;
}
