#pragma once

#include <string_view>

bool run_review_scenario(std::string_view name);

namespace framed_echo::review {

bool scenario_framing();
bool scenario_slow_isolation();
bool scenario_disconnect_cleanup();

} // namespace framed_echo::review
