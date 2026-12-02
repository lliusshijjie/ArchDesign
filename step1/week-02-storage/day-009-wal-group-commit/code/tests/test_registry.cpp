#include "test_support.hpp"

namespace mini_wal::test {

void batching();
void short_tail();
void corrupt_record();
void sync_failure();

const std::array<Scenario, 4>& scenarios() {
    static constexpr std::array cases{
        Scenario{"batching", batching},
        Scenario{"short-tail", short_tail},
        Scenario{"corrupt-record", corrupt_record},
        Scenario{"sync-failure", sync_failure},
    };
    return cases;
}

}  // namespace mini_wal::test
