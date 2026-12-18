#include "flow_scenarios.hpp"
#include "flow_control.hpp"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error("Assertion failed: " + msg);
    }
}

}  // namespace

int runFastVsSlowReaderScenario()
{
    std::cout << "=== Scenario 1: fast_vs_slow_reader_backpressure ===\n";

    FlowControlConfig cfg;
    cfg.initial_conn_window = 512;
    cfg.initial_stream_window = 128;
    cfg.max_frame_size = 64;
    cfg.max_send_buffer_bytes = 192;
    cfg.stream_announce_threshold = 64;
    cfg.conn_announce_threshold = 64;

    // A. 快读端：每发 64B 立刻消费 64B，总发送 512B 零背压拒接，峰值写缓冲仅 64B。
    {
        FlowControlTransport fast(cfg);
        fast.openStream(1);
        std::string received;
        int backpressure_hits = 0;
        for (int i = 0; i < 8; ++i) {
            const std::string chunk(64, static_cast<char>('A' + i));
            if (fast.enqueueWrite(1, chunk) == EnqueueResult::kBackpressureFull) {
                ++backpressure_hits;
            }
            fast.pumpTransmit();
            received += fast.consumeRecv(1, 64);
        }
        const auto st = fast.streamStats(1);
        require(backpressure_hits == 0 && received.size() == 512 &&
                    st.peak_send_buf_bytes == 64 && st.stalled_on_stream_window == 0,
                "fast reader never triggers backpressure or window stall");
        std::cout << "[fast reader] sent=" << st.total_bytes_sent << "B peak_send_buf="
                  << st.peak_send_buf_bytes << "B backpressure_hits=" << backpressure_hits
                  << " window_updates=" << st.stream_window_updates_sent << "\n";
    }

    // B. 慢读端：前 6 次 64B 写入期间读端不消费。
    // 窗口 128B 耗尽后，后续字节滞留在 send_buf（上限 192B），第 6 次触发背压拒接，
    // 直到读端分批消费并回发 WINDOW_UPDATE，剩余字节才全部送达。
    {
        FlowControlTransport slow(cfg);
        slow.openStream(1);
        int backpressure_hits = 0;
        size_t accepted_chunks = 0;
        std::string expected;
        for (int i = 0; i < 8; ++i) {
            const std::string chunk(64, static_cast<char>('a' + i));
            const EnqueueResult r = slow.enqueueWrite(1, chunk);
            if (r == EnqueueResult::kOk) {
                expected += chunk;
                ++accepted_chunks;
            } else {
                ++backpressure_hits;
            }
            slow.pumpTransmit();
        }

        const auto mid = slow.streamStats(1);
        require(mid.total_bytes_sent == 128 && mid.send_window == 0,
                "slow reader stalls wire transmission strictly at initial_stream_window=128B");
        require(mid.send_buf_bytes == 192 && mid.peak_send_buf_bytes <= cfg.max_send_buffer_bytes,
                "bounded send buffer caps memory at 192B");
        require(backpressure_hits == 3 && accepted_chunks == 5,
                "3 excess 64B chunks rejected with kBackpressureFull");
        require(mid.stalled_on_stream_window > 0, "stream window stall observed");

        // 慢读端开始逐步消费，触发 WINDOW_UPDATE 恢复发送。
        std::string drained;
        while (drained.size() < expected.size()) {
            drained += slow.consumeRecv(1, 64);
            slow.pumpTransmit();
        }
        const auto end = slow.streamStats(1);
        require(drained == expected && end.send_buf_bytes == 0 && end.stream_window_updates_sent >= 4,
                "all buffered bytes drain cleanly once WINDOW_UPDATE arrives");
        std::cout << "[slow reader] mid_sent=" << mid.total_bytes_sent
                  << "B peak_send_buf=" << end.peak_send_buf_bytes
                  << "B backpressure_hits=" << backpressure_hits
                  << " stream_stalls=" << end.stalled_on_stream_window
                  << " drained=" << drained.size() << "B\n";
    }

    std::cout << "PASS: Scenario 1 verified fast vs slow reader, bounded send buffer, and WINDOW_UPDATE resume.\n";
    return 0;
}

int runMultiplexedWindowScenario()
{
    std::cout << "=== Scenario 2: multiplexed_isolation_vs_conn_starvation ===\n";

    // Part A: conn_window(512B) > stream_window(128B) -> 慢流 Stream 1 仅打满自己的 128B 窗口，
    // 同连接上的健康流 Stream 3 仍畅通发完 256B。
    {
        FlowControlConfig cfg;
        cfg.initial_conn_window = 512;
        cfg.initial_stream_window = 128;
        cfg.max_frame_size = 64;
        cfg.max_send_buffer_bytes = 256;

        FlowControlTransport tr(cfg);
        tr.openStream(1);
        tr.openStream(3);

        // Stream 1 塞入 256B 且不读 -> 发出 128B 后被自己的 stream_window 卡住，conn_window 仍剩 384B。
        require(tr.enqueueWrite(1, std::string(256, 'S')) == EnqueueResult::kOk, "s1 enqueue");
        tr.pumpTransmit();
        require(tr.streamStats(1).total_bytes_sent == 128 && tr.streamStats(1).send_window == 0,
                "stream 1 stalled at its own 128B stream window");
        require(tr.connSendWindow() == 384, "connection window still has 384B for healthy streams");

        // Stream 3 正常收发 256B 完全不受 Stream 1 拖累。
        std::string s3_got;
        for (int i = 0; i < 4; ++i) {
            require(tr.enqueueWrite(3, std::string(64, 'H')) == EnqueueResult::kOk, "s3 enqueue");
            tr.pumpTransmit();
            s3_got += tr.consumeRecv(3, 64);
        }
        require(s3_got.size() == 256 && tr.streamStats(3).stalled_on_conn_window == 0,
                "healthy stream 3 completes 256B without starving");
        std::cout << "[isolated conn=512 stream=128] s1_sent=" << tr.streamStats(1).total_bytes_sent
                  << "B(stalled) s3_completed=" << s3_got.size()
                  << "B conn_win_left=" << tr.connSendWindow() << "B\n";
    }

    // Part B: 对比反例 —— conn_window(128B) == stream_window(128B)。
    // 慢流 Stream 1 把整条连接的 128B 吃干且不消费时，健康流 Stream 3 也会被连接级窗口饿死，
    // 直到 Stream 1 消费并回发连接级 WINDOW_UPDATE(0)！
    {
        FlowControlConfig cfg;
        cfg.initial_conn_window = 128;
        cfg.initial_stream_window = 128;
        cfg.max_frame_size = 64;
        cfg.max_send_buffer_bytes = 256;
        cfg.stream_announce_threshold = 64;
        cfg.conn_announce_threshold = 64;

        FlowControlTransport tr(cfg);
        tr.openStream(1);
        tr.openStream(3);

        require(tr.enqueueWrite(1, std::string(128, 'S')) == EnqueueResult::kOk, "s1 fills conn window");
        tr.pumpTransmit();
        require(tr.connSendWindow() == 0, "connection window depleted by stream 1");

        require(tr.enqueueWrite(3, std::string(64, 'H')) == EnqueueResult::kOk, "s3 writes 64B");
        tr.pumpTransmit();
        require(tr.streamStats(3).total_bytes_sent == 0 && tr.streamStats(3).stalled_on_conn_window > 0,
                "stream 3 starved at conn_window == 0 despite stream3_window == 128B");

        // Stream 1 消费 64B -> 触发连接级 WINDOW_UPDATE(0, 64) -> Stream 3 立即恢复送出 64B。
        tr.consumeRecv(1, 64);
        tr.pumpTransmit();
        require(tr.streamStats(3).total_bytes_sent == 64 && tr.connWindowUpdatesSent() >= 1,
                "WINDOW_UPDATE(0) unblocks stream 3");
        std::cout << "[starved conn=128 stream=128] s3_conn_stalls="
                  << tr.streamStats(3).stalled_on_conn_window
                  << " after_conn_wu_s3_sent=" << tr.streamStats(3).total_bytes_sent << "B\n";
    }

    std::cout << "PASS: Scenario 2 verified stream isolation vs connection-window head-of-line starvation.\n";
    return 0;
}

int runWindowThresholdAndErrorsScenario()
{
    std::cout << "=== Scenario 3: window_update_threshold_and_errors ===\n";

    FlowControlConfig cfg;
    cfg.initial_conn_window = 256;
    cfg.initial_stream_window = 128;
    cfg.stream_announce_threshold = 64;
    cfg.conn_announce_threshold = 64;

    FlowControlTransport tr(cfg);
    tr.openStream(1);
    require(tr.enqueueWrite(1, std::string(96, 'W')) == EnqueueResult::kOk, "enqueue 96B");
    tr.pumpTransmit();

    // 读 32B < 阈值 64B：不发 WINDOW_UPDATE；再读 32B 累计 64B：一次性发 WINDOW_UPDATE(64)。
    tr.consumeRecv(1, 32);
    require(tr.streamStats(1).stream_window_updates_sent == 0 && tr.streamStats(1).send_window == 32,
            "below threshold: WINDOW_UPDATE suppressed");
    tr.consumeRecv(1, 32);
    require(tr.streamStats(1).stream_window_updates_sent == 1 && tr.streamStats(1).send_window == 96,
            "at threshold: WINDOW_UPDATE(64) restores stream window from 32 -> 96");

    // 协议违规校验：增量为 0 或相加超过 2^31 - 1 必须报 FLOW_CONTROL_ERROR。
    const auto r_zero = tr.applyWindowUpdate(1, 0);
    const auto r_overflow = tr.applyWindowUpdate(1, 0x7FFFFFFFU);
    const auto r_conn_overflow = tr.applyWindowUpdate(0, 0x7FFFFFFFU);
    require(r_zero == WindowUpdateResult::kFlowControlErrorZeroIncrement, "zero increment rejected");
    require(r_overflow == WindowUpdateResult::kFlowControlErrorOverflow, "stream window overflow rejected");
    require(r_conn_overflow == WindowUpdateResult::kFlowControlErrorOverflow, "conn window overflow rejected");

    std::cout << "[threshold] after 32B: wu=0; after 64B: wu=1 window=" << tr.streamStats(1).send_window
              << "B\n";
    std::cout << "[errors] inc=0 -> " << windowUpdateResultName(r_zero)
              << ", stream_overflow -> " << windowUpdateResultName(r_overflow) << "\n";
    std::cout << "PASS: Scenario 3 verified WINDOW_UPDATE batching threshold and FLOW_CONTROL_ERROR guards.\n";
    return 0;
}

int runAllScenarios()
{
    if (runFastVsSlowReaderScenario() != 0) {
        return 1;
    }
    if (runMultiplexedWindowScenario() != 0) {
        return 1;
    }
    if (runWindowThresholdAndErrorsScenario() != 0) {
        return 1;
    }
    std::cout << "ALL DAY 026 SCENARIOS PASSED\n";
    return 0;
}
