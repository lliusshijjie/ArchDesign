#include "watermark_scenarios.hpp"

#include "tumbling_window_operator.hpp"
#include "watermark_generator.hpp"

#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error(msg);
    }
}

}  // namespace

int runOutOfOrderWindowScenario()
{
    BoundedOutOfOrdernessGenerator wm_gen(200);
    TumblingEventTimeWindowOperator window_op(1000, 0);

    const std::vector<StreamEvent> events = {
        {"u1", 900, 10},
        {"u1", 400, 20},
        {"u1", 1100, 5},   // wm = 899 < 999 -> [0,1000) must not fire yet
        {"u1", 800, 30},   // still on time for [0,1000)
        {"u1", 1250, 7},   // wm = 1049 >= 999 -> fires [0,1000) with sum=60
    };

    std::vector<WindowEmission> emitted;
    for (const auto& ev : events) {
        const auto late_upd = window_op.processEvent(ev);
        require(late_upd.empty(), "unexpected late update");
        wm_gen.onEvent(ev.timestamp_ms);
        const auto fired = window_op.advanceWatermark(wm_gen.currentWatermark());
        if (ev.timestamp_ms == 1100) {
            require(wm_gen.currentWatermark() == 899, "expected watermark 899 at ts=1100");
            require(fired.empty(), "window [0,1000) fired too early");
        }
        emitted.insert(emitted.end(), fired.begin(), fired.end());
    }

    require(emitted.size() == 1, "expected exactly 1 window emission");
    require(emitted[0].start_ms == 0 && emitted[0].end_ms == 1000, "wrong window bounds");
    require(emitted[0].sum == 60 && emitted[0].count == 3, "expected sum=60 count=3");
    require(window_op.sideOutput().empty(), "expected no dropped events");

    std::cout << "[day044 out-of-order] wm=" << wm_gen.currentWatermark()
              << " fired_sum=" << emitted[0].sum
              << " count=" << emitted[0].count << "\n";
    return 0;
}

int runAllowedLatenessSideOutputScenario()
{
    TumblingEventTimeWindowOperator window_op(1000, 300);

    require(window_op.processEvent({"u1", 200, 10}).empty(), "unexpected fire");
    require(window_op.processEvent({"u1", 800, 20}).empty(), "unexpected fire");

    const auto initial = window_op.advanceWatermark(1000);
    require(initial.size() == 1 && !initial[0].is_late_update, "expected initial fire");
    require(initial[0].sum == 30, "expected initial sum 30");
    require(window_op.activeWindowCount() == 1, "window should stay retained during allowed lateness");

    // Advance within allowed lateness (purge boundary is 1299).
    require(window_op.advanceWatermark(1100).empty(), "no extra emission expected");
    const auto late_update = window_op.processEvent({"u1", 750, 15});
    require(late_update.size() == 1 && late_update[0].is_late_update, "expected late update");
    require(late_update[0].sum == 45 && late_update[0].count == 3, "expected updated sum=45");

    // Advance past purge boundary (1299).
    require(window_op.advanceWatermark(1400).empty(), "purge must not re-emit");
    require(window_op.activeWindowCount() == 0, "expired window should be purged");

    // Droppable late event goes to side output.
    const auto after_purge = window_op.processEvent({"u1", 600, 99});
    require(after_purge.empty(), "dropped event must not emit window");
    require(window_op.sideOutput().size() == 1, "expected 1 event in side output");
    require(window_op.sideOutput()[0].event.value == 99, "wrong side output payload");

    std::cout << "[day044 lateness-side-output] initial=" << initial[0].sum
              << " updated=" << late_update[0].sum
              << " side_output=" << window_op.sideOutput().size() << "\n";
    return 0;
}

int runMultiChannelIdleWatermarkScenario()
{
    MultiInputWatermarkTracker tracker(2);
    TumblingEventTimeWindowOperator window_op(1000, 0);

    require(window_op.processEvent({"u1", 300, 42}).empty(), "unexpected fire");

    const int64_t wm1 = tracker.updateChannel(0, 2000);
    require(wm1 == INT64_MIN, "stalled channel 1 must hold combined watermark back");

    const int64_t wm2 = tracker.updateChannel(1, 500);
    require(wm2 == 500, "combined watermark should be min(2000, 500)");
    require(window_op.advanceWatermark(wm2).empty(), "window [0,1000) should still wait");

    const int64_t wm3 = tracker.markIdle(1, true);
    require(wm3 == 2000, "marking stalled channel idle must unblock watermark to 2000");

    const auto fired = window_op.advanceWatermark(wm3);
    require(fired.size() == 1 && fired[0].sum == 42, "window should fire once idle channel unblocks");

    std::cout << "[day044 multi-channel-idle] before_idle=" << wm2
              << " after_idle=" << wm3
              << " fired=" << fired.size() << "\n";
    return 0;
}

int runAllScenarios()
{
    if (runOutOfOrderWindowScenario() != 0) return 1;
    if (runAllowedLatenessSideOutputScenario() != 0) return 1;
    if (runMultiChannelIdleWatermarkScenario() != 0) return 1;
    return 0;
}
