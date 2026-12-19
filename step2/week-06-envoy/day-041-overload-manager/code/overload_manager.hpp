#pragma once

#include "overload_types.hpp"

#include <map>
#include <vector>

// 模拟 Envoy OverloadManager（对应 source/server/overload_manager_impl.cc）：
// 依据资源压力（0.0 ~ 1.0）与迟滞阈值（activate / recover）驱动多级过载动作状态。
class OverloadManager {
public:
    void addTrigger(ActionTriggerConfig trigger);
    void updatePressure(double pressure);

    bool isActionActive(OverloadAction action) const;
    double currentPressure() const { return pressure_; }

private:
    double pressure_ = 0.0;
    std::vector<ActionTriggerConfig> triggers_;
    std::map<OverloadAction, bool> active_actions_;
};
