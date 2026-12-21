#include "history_scenarios.hpp"

#include "reader_history.hpp"
#include "writer_history.hpp"

#include <iostream>
#include <stdexcept>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error(msg);
    }
}

}  // namespace

int runKeepLastDepthEvictionScenario()
{
    WriterHistory h3(HistoryQos{HistoryKind::KeepLast, 3}, ResourceLimitsQos{10});
    WriterHistory h5(HistoryQos{HistoryKind::KeepLast, 5}, ResourceLimitsQos{10});
    for (int64_t seq = 1; seq <= 8; ++seq) {
        require(h3.addChange(seq, "p" + std::to_string(seq)) == WriteStatus::Ok, "KeepLast must not block");
        require(h5.addChange(seq, "p" + std::to_string(seq)) == WriteStatus::Ok, "KeepLast must not block");
    }

    const auto r3 = h3.retainedChanges();
    require(r3.size() == 3 && r3[0].seq == 6 && r3[2].seq == 8, "KeepLast(3) must retain {6,7,8}");
    require(h3.metrics().evicted == 5, "KeepLast(3) must evict 5 samples");

    const auto r5 = h5.retainedChanges();
    require(r5.size() == 5 && r5[0].seq == 4 && r5[4].seq == 8, "KeepLast(5) must retain {4,5,6,7,8}");
    require(h5.metrics().evicted == 3, "KeepLast(5) must evict 3 samples");

    std::cout << "[day052 keep-last-eviction] depth3_evicted=" << h3.metrics().evicted
              << " depth5_evicted=" << h5.metrics().evicted << "\n";
    return 0;
}

int runKeepAllResourceLimitScenario()
{
    WriterHistory wh(HistoryQos{HistoryKind::KeepAll, 0}, ResourceLimitsQos{4});
    for (int64_t seq = 1; seq <= 4; ++seq) {
        require(wh.addChange(seq, "m" + std::to_string(seq)) == WriteStatus::Ok, "first 4 must fit");
    }
    require(wh.addChange(5, "m5") == WriteStatus::ResourceLimitReached,
            "5th sample must hit ResourceLimitReached");
    require(wh.metrics().rejected == 1, "expected 1 rejection");

    // Slow reader ACKs up to seq 2, freeing 2 slots.
    require(wh.acknowledgeUpTo(2) == 2, "expected 2 acked samples removed");
    require(wh.addChange(5, "m5") == WriteStatus::Ok, "seq 5 must now succeed");
    require(wh.addChange(6, "m6") == WriteStatus::Ok, "seq 6 must now succeed");
    require(wh.metrics().stored == 4 && wh.metrics().evicted == 0, "KeepAll must never evict");

    std::cout << "[day052 keep-all-limit] stored=" << wh.metrics().stored
              << " evicted=0 rejected=" << wh.metrics().rejected << "\n";
    return 0;
}

int runSlowReaderCacheRetentionScenario()
{
    ReaderHistory rh(HistoryQos{HistoryKind::KeepLast, 2}, ResourceLimitsQos{8});
    for (int64_t seq = 1; seq <= 6; ++seq) {
        require(rh.receiveChange(CacheChange{seq, "r" + std::to_string(seq)}) == WriteStatus::Ok,
                "KeepLast reader must accept new sample");
    }
    require(rh.metrics().evicted == 4, "slow reader must overwrite 4 older samples");

    const auto peeked = rh.readAll();
    require(peeked.size() == 2 && peeked[0].seq == 5 && peeked[1].seq == 6,
            "readAll must return {5,6}");
    require(rh.metrics().stored == 2, "readAll must not remove samples");

    const auto taken = rh.takeAll();
    require(taken.size() == 2 && taken[0].seq == 5 && taken[1].seq == 6,
            "takeAll must return {5,6}");
    require(rh.metrics().stored == 0, "takeAll must empty cache");

    std::cout << "[day052 slow-reader-retention] overwritten=4 peek_kept=2 after_take=0\n";
    return 0;
}

int runAllScenarios()
{
    if (runKeepLastDepthEvictionScenario() != 0) return 1;
    if (runKeepAllResourceLimitScenario() != 0) return 1;
    if (runSlowReaderCacheRetentionScenario() != 0) return 1;
    return 0;
}
