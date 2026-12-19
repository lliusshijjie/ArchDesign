#include "outlier_scenarios.hpp"
#include "outlier_detector.hpp"

#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error("Assertion failed: " + msg);
    }
}

}  // namespace

int runConsecutive5xxEjectAndRecoverScenario()
{
    std::cout << "=== Scenario 1: consecutive_5xx_eject_and_recover ===\n";

    OutlierDetector od(OutlierConfig{
        /*consecutive_5xx_threshold=*/3,
        /*base_ejection_time_ms=*/100,
        /*max_ejection_time_ms=*/500,
        /*max_ejection_percent=*/50,
        /*healthy_panic_threshold=*/50
    });
    od.addHost("h1");
    od.addHost("h2");
    od.addHost("h3");

    // 404/200 会清零连续 5xx 计数，不会误摘除。
    require(!od.recordHttpResponse("h2", 503, 10), "5xx #1");
    require(!od.recordHttpResponse("h2", 503, 20), "5xx #2");
    require(!od.recordHttpResponse("h2", 404, 25), "404 resets consecutive_5xx");
    require(od.hostState("h2").consecutive_5xx == 0 && !od.hostState("h2").ejected, "not ejected");

    // 连续 3 次 503 在 t=60 触发摘除（100ms 窗口，至 t=160）。
    require(!od.recordHttpResponse("h2", 503, 40), "5xx #1");
    require(!od.recordHttpResponse("h2", 503, 50), "5xx #2");
    require(od.recordHttpResponse("h2", 503, 60), "5xx #3 ejects h2");
    require(od.routableHosts() == std::vector<std::string>({"h1", "h3"}), "h2 removed from routable");

    // t=150 尚未到期；t=165 自动恢复接流。
    require(od.checkUneject(150) == 0 && od.hostState("h2").ejected, "still ejected at t=150");
    require(od.checkUneject(165) == 1 && !od.hostState("h2").ejected, "h2 recovered at t=165");
    require(od.routableHosts().size() == 3, "all 3 hosts routable after recovery");

    std::cout << "[eject/recover] h2 ejected_at=60 duration=100ms recovered_at=165 routable=3\n";
    std::cout << "PASS: Scenario 1 verified consecutive-5xx ejection, 4xx reset, and automatic recovery.\n";
    return 0;
}

int runExponentialBackoffReEjectScenario()
{
    std::cout << "=== Scenario 2: exponential_backoff_re_eject ===\n";

    OutlierDetector od(OutlierConfig{2, 100, 250, 50, 50});
    od.addHost("h1");
    od.addHost("h2");
    od.addHost("h3");

    // 第 1 次摘除：100ms * 1 = 100ms。
    od.recordHttpResponse("h1", 500, 0);
    require(od.recordHttpResponse("h1", 500, 10), "1st ejection");
    require(od.hostState("h1").last_ejection_duration_ms == 100, "1st duration=100ms");

    // 恢复后再次连续失败 -> 第 2 次摘除：100ms * 2 = 200ms。
    require(od.checkUneject(120) == 1, "1st recovery");
    od.recordHttpResponse("h1", 502, 125);
    require(od.recordHttpResponse("h1", 502, 130), "2nd ejection");
    require(od.hostState("h1").last_ejection_duration_ms == 200, "2nd duration=200ms");

    // 第 3 次摘除：100ms * 3 = 300ms -> 被 max_ejection_time_ms=250ms 封顶！
    require(od.checkUneject(340) == 1, "2nd recovery");
    od.recordHttpResponse("h1", 503, 345);
    require(od.recordHttpResponse("h1", 503, 350), "3rd ejection");
    require(od.hostState("h1").last_ejection_duration_ms == 250, "3rd duration capped at 250ms");

    std::cout << "[re-eject] durations=100ms -> 200ms -> 250ms(capped)\n";
    std::cout << "PASS: Scenario 2 verified growing ejection duration capped at max_ejection_time_ms.\n";
    return 0;
}

int runMaxEjectionPercentAndPanicScenario()
{
    std::cout << "=== Scenario 3: max_ejection_percent_and_panic ===\n";

    // 2 台实例，max_ejection_percent=50%，healthy_panic_threshold=60%。
    // 摘除 h1（50%）后，不能再摘除 h2（被上限拦截）；同时因健康比例 50% < 60%，进入 panic 模式保留所有实例兜底。
    OutlierDetector od(OutlierConfig{2, 100, 500, 50, 60});
    od.addHost("h1");
    od.addHost("h2");

    od.recordHttpResponse("h1", 503, 0);
    require(od.recordHttpResponse("h1", 503, 10), "h1 ejected (50%)");

    od.recordHttpResponse("h2", 503, 15);
    require(!od.recordHttpResponse("h2", 503, 20), "h2 blocked by max_ejection_percent=50%");
    require(od.ejectionBlockedByCapCount() == 1 && !od.hostState("h2").ejected, "cap counter incremented");

    require(od.isPanicMode() && od.routableHosts().size() == 2,
            "panic threshold (healthy 50% < 60%) keeps all hosts routable as last resort");

    std::cout << "[cap+panic] blocked_by_cap=" << od.ejectionBlockedByCapCount()
              << " panic_mode=" << (od.isPanicMode() ? 1 : 0)
              << " routable=" << od.routableHosts().size() << "\n";
    std::cout << "PASS: Scenario 3 verified max_ejection_percent cap and panic-mode fallback.\n";
    return 0;
}

int runAllScenarios()
{
    if (runConsecutive5xxEjectAndRecoverScenario() != 0) {
        return 1;
    }
    if (runExponentialBackoffReEjectScenario() != 0) {
        return 1;
    }
    if (runMaxEjectionPercentAndPanicScenario() != 0) {
        return 1;
    }
    std::cout << "ALL DAY 040 SCENARIOS PASSED\n";
    return 0;
}
