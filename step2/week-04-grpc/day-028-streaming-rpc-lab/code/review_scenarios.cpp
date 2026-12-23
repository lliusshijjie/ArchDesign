#include "review_scenarios.hpp"
#include "budgeted_rpc_engine.hpp"

#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error("Assertion failed: " + msg);
    }
}

}  // namespace

int runFramedHalfCloseHealthyScenario()
{
    std::cout << "=== Scenario 1: framed_half_close_healthy_flow ===\n";

    EndpointConfig cfg;
    cfg.initial_conn_window = 512;
    cfg.initial_stream_window = 160;
    cfg.max_frame_size = 20;
    cfg.max_send_buffer_bytes = 256;
    cfg.window_announce_threshold = 48;

    BudgetedHttp2Endpoint ep(cfg);
    LabStatusCode done_status = LabStatusCode::kInternal;
    int cleanup_calls = 0;
    ep.openStream(1,
                  std::chrono::milliseconds(1000),
                  [&](LabStatusCode st) { done_status = st; },
                  [&]() { ++cleanup_calls; });

    // 客户端发送 3 条请求后半关闭；服务端对每条请求回显 2 条消息（共 6 条跨 20B HTTP/2 DATA 帧）。
    require(ep.clientSendMessage(1, "order-1") == SendResult::kOk, "send 1");
    require(ep.clientSendMessage(1, "order-2") == SendResult::kOk, "send 2");
    require(ep.clientSendMessage(1, "order-3") == SendResult::kOk, "send 3");
    require(ep.clientHalfClose(1), "client half-close");
    require(ep.clientSendMessage(1, "after-close") == SendResult::kStreamClosed,
            "write after half-close rejected");

    std::string req;
    while (ep.serverRecvMessage(1, req)) {
        require(ep.serverSendMessage(1, req + ":ack-a") == SendResult::kOk, "reply a");
        require(ep.serverSendMessage(1, req + ":ack-b") == SendResult::kOk, "reply b");
    }
    require(ep.serverSawClientEof(1), "server observed client EOF");
    require(ep.serverFinish(1, LabStatusCode::kOk), "server Finish(OK)");

    std::vector<std::string> got;
    for (int round = 0; round < 32; ++round) {
        ep.pumpServerToClient();
        ep.clientConsumeWire(1, 32);
        std::string msg;
        while (ep.clientPopMessage(1, msg)) {
            got.push_back(msg);
        }
        if (ep.snapshot(1).state == LabStreamState::kClosed) {
            break;
        }
    }

    const std::vector<std::string> expected{
        "order-1:ack-a", "order-1:ack-b",
        "order-2:ack-a", "order-2:ack-b",
        "order-3:ack-a", "order-3:ack-b"
    };
    const auto snap = ep.snapshot(1);
    require(got == expected, "all 6 framed replies decoded in order");
    require(snap.state == LabStreamState::kClosed && done_status == LabStatusCode::kOk,
            "stream closed cleanly with OK");
    require(snap.on_done_count == 1 && cleanup_calls == 1 && snap.pending_lpm_bytes == 0,
            "single OnDone, single cleanup, zero pending LPM bytes");
    require(snap.data_frames_sent >= 5, "messages sliced across multiple 20B HTTP/2 DATA frames");

    std::cout << "[healthy stream=1] replies=" << got.size()
              << " data_frames=" << snap.data_frames_sent
              << " window_updates=" << snap.window_updates_sent
              << " status=" << labStatusName(snap.final_status) << "\n";
    std::cout << "PASS: Scenario 1 verified framed LPM + half-close + single OnDone.\n";
    return 0;
}

int runSlowReaderIsolationScenario()
{
    std::cout << "=== Scenario 2: slow_reader_isolation_and_flow_control ===\n";

    EndpointConfig cfg;
    cfg.initial_conn_window = 512;
    cfg.initial_stream_window = 96;
    cfg.max_frame_size = 24;
    cfg.max_send_buffer_bytes = 128;
    cfg.window_announce_threshold = 48;

    BudgetedHttp2Endpoint ep(cfg);
    ep.openStream(1, std::chrono::milliseconds(1000));
    ep.openStream(3, std::chrono::milliseconds(1000));

    // Stream 3 成为慢读客户端：服务端连写多条 35B+5B=40B 的 LPM，耗尽 Stream 3 的 96B 窗口并触顶 128B 有界缓冲。
    int s3_backpressure = 0;
    int s3_accepted = 0;
    for (int i = 0; i < 8; ++i) {
        const std::string body = "slow-" + std::to_string(i) + "-" + std::string(28, 'Z');
        if (ep.serverSendMessage(3, body) == SendResult::kOk) {
            ++s3_accepted;
        } else {
            ++s3_backpressure;
        }
        ep.pumpServerToClient();
    }
    const auto s3_mid = ep.snapshot(3);
    require(s3_mid.s2c_send_window == 0 && s3_mid.stalled_on_window > 0,
            "slow stream 3 stalled on its own 96B stream window");
    require(s3_backpressure > 0 && s3_mid.peak_s2c_send_buf_bytes <= cfg.max_send_buffer_bytes,
            "bounded send buffer caps slow stream memory");

    // 与此同时，同连接上的健康流 Stream 1 正常完成发包、半关闭与 3 条回显，全程零饿死。
    require(ep.clientSendMessage(1, "fast-req") == SendResult::kOk, "s1 req");
    require(ep.clientHalfClose(1), "s1 half-close");
    std::string req;
    require(ep.serverRecvMessage(1, req) && req == "fast-req", "s1 server recv");
    for (int i = 0; i < 3; ++i) {
        require(ep.serverSendMessage(1, "fast-reply-" + std::to_string(i)) == SendResult::kOk, "s1 reply");
    }
    require(ep.serverFinish(1, LabStatusCode::kOk), "s1 finish");

    std::vector<std::string> s1_got;
    for (int r = 0; r < 16 && ep.snapshot(1).state != LabStreamState::kClosed; ++r) {
        ep.pumpServerToClient();
        ep.clientConsumeWire(1, 48);
        std::string m;
        while (ep.clientPopMessage(1, m)) {
            s1_got.push_back(m);
        }
    }
    require(s1_got.size() == 3 && ep.snapshot(1).state == LabStreamState::kClosed &&
                ep.snapshot(1).final_status == LabStatusCode::kOk,
            "healthy stream 1 completes cleanly despite stalled stream 3");

    // Stream 3 恢复读取，WINDOW_UPDATE 推动积压字节全部排空。
    require(ep.serverFinish(3, LabStatusCode::kOk), "s3 finish");
    std::vector<std::string> s3_got;
    for (int r = 0; r < 32 && ep.snapshot(3).state != LabStreamState::kClosed; ++r) {
        ep.clientConsumeWire(3, 48);
        ep.pumpServerToClient();
        std::string m;
        while (ep.clientPopMessage(3, m)) {
            s3_got.push_back(m);
        }
    }
    const auto s3_end = ep.snapshot(3);
    require(static_cast<int>(s3_got.size()) == s3_accepted && s3_end.state == LabStreamState::kClosed &&
                s3_end.window_updates_sent >= 2,
            "slow stream 3 resumes via WINDOW_UPDATE and drains completely");

    std::cout << "[isolation] s3_backpressure=" << s3_backpressure
              << " s3_peak_buf=" << s3_end.peak_s2c_send_buf_bytes
              << "B s1_healthy_replies=" << s1_got.size()
              << " s3_drained=" << s3_got.size()
              << " s3_wu=" << s3_end.window_updates_sent << "\n";
    std::cout << "PASS: Scenario 2 verified slow-reader backpressure and healthy-stream isolation.\n";
    return 0;
}

int runDeadlineAndCancelScenario()
{
    std::cout << "=== Scenario 3: deadline_and_cancel_under_backpressure ===\n";

    EndpointConfig cfg;
    cfg.initial_conn_window = 512;
    cfg.initial_stream_window = 64;
    cfg.max_frame_size = 32;
    cfg.max_send_buffer_bytes = 128;

    BudgetedHttp2Endpoint ep(cfg);

    // Part A: Stream 5 在慢读背压状态下耗尽 60ms deadline -> RST_STREAM(DEADLINE_EXCEEDED) 并释放积压写缓冲。
    LabStatusCode s5_done = LabStatusCode::kOk;
    int s5_cleanups = 0;
    ep.openStream(5,
                  std::chrono::milliseconds(60),
                  [&](LabStatusCode st) { s5_done = st; },
                  [&]() { ++s5_cleanups; });
    for (int i = 0; i < 4; ++i) {
        ep.serverSendMessage(5, std::string(35, 'D'));
        ep.pumpServerToClient();
    }
    require(ep.snapshot(5).s2c_send_buf_bytes > 0 && ep.snapshot(5).s2c_send_window == 0,
            "stream 5 stalled with buffered bytes before deadline");

    std::this_thread::sleep_for(std::chrono::milliseconds(75));
    const size_t expired = ep.checkDeadlines();
    const auto s5 = ep.snapshot(5);
    require(expired == 1 && s5.state == LabStreamState::kClosed &&
                s5_done == LabStatusCode::kDeadlineExceeded &&
                s5.s2c_send_buf_bytes == 0 && s5.on_done_count == 1 && s5_cleanups == 1,
            "deadline expiry frees stalled send buffer and fires single OnDone(DEADLINE_EXCEEDED)");
    require(ep.connSendWindow() == cfg.initial_conn_window, "deadline restores the shared connection window");

    // Part B: Stream 7 拥有 2000ms 宽松预算，在收发中途主动 cancelStream() -> RST_STREAM(CANCELLED)。
    LabStatusCode s7_done = LabStatusCode::kOk;
    int s7_cleanups = 0;
    ep.openStream(7,
                  std::chrono::milliseconds(2000),
                  [&](LabStatusCode st) { s7_done = st; },
                  [&]() { ++s7_cleanups; });
    require(ep.clientSendMessage(7, "in-flight") == SendResult::kOk, "s7 send");
    require(ep.cancelStream(7, LabStatusCode::kCancelled), "explicit cancel succeeds");
    // 重复取消或写包均被安全忽略/拒绝。
    require(!ep.cancelStream(7, LabStatusCode::kCancelled), "second cancel is no-op");
    require(ep.serverSendMessage(7, "late") == SendResult::kStreamClosed, "write after cancel rejected");

    const auto s7 = ep.snapshot(7);
    require(s7.state == LabStreamState::kClosed && s7_done == LabStatusCode::kCancelled &&
                s7.on_done_count == 1 && s7_cleanups == 1 && ep.rstFramesSent() == 2,
            "explicit cancel triggers RST_STREAM, single cleanup, and single OnDone(CANCELLED)");

    std::cout << "[deadline s5] status=" << labStatusName(s5.final_status)
              << " send_buf_after=" << s5.s2c_send_buf_bytes << "B on_done=" << s5.on_done_count << "\n";
    std::cout << "[cancel s7] status=" << labStatusName(s7.final_status)
              << " rst_frames=" << ep.rstFramesSent() << " on_done=" << s7.on_done_count << "\n";
    std::cout << "PASS: Scenario 3 verified deadline expiry and explicit cancellation cleanup.\n";
    return 0;
}

int runRetryCommitIntegrationScenario()
{
    std::cout << "=== Scenario 4: retry_commit_boundary_integration ===\n";

    RetryBidiClient retry_client(3);

    // A. 响应头前 UNAVAILABLE（后端尚未发 Initial-Metadata）-> 安全重试，第 2 次在全新流上成功。
    const RetryBidiResult pre_res = retry_client.execute(
        [](int attempt, bool& out_headers_received, std::string& out_reply) {
            BudgetedHttp2Endpoint ep;
            const uint32_t sid = static_cast<uint32_t>(attempt * 2 - 1);
            ep.openStream(sid, std::chrono::milliseconds(500));
            ep.clientSendMessage(sid, "idempotent-query");
            ep.clientHalfClose(sid);

            if (attempt == 1) {
                // 未发送 Initial-Metadata 即连接瞬断。
                ep.serverFinish(sid, LabStatusCode::kUnavailable);
                out_headers_received = ep.snapshot(sid).initial_headers_sent;
                return LabStatusCode::kUnavailable;
            }
            ep.serverSendInitialHeaders(sid);
            out_headers_received = ep.snapshot(sid).initial_headers_sent;
            ep.serverSendMessage(sid, "query-ok");
            ep.serverFinish(sid, LabStatusCode::kOk);
            ep.pumpServerToClient();
            ep.clientConsumeWire(sid, 64);
            ep.clientPopMessage(sid, out_reply);
            return ep.snapshot(sid).final_status;
        });
    require(pre_res.attempts == 2 && pre_res.final_status == LabStatusCode::kOk &&
                pre_res.reply == "query-ok",
            "pre-header UNAVAILABLE retries and succeeds on attempt 2");

    // B. 响应头后中途 UNAVAILABLE -> 已提交，绝不重试（attempts == 1）。
    const RetryBidiResult post_res = retry_client.execute(
        [](int attempt, bool& out_headers_received, std::string& /*out_reply*/) {
            BudgetedHttp2Endpoint ep;
            const uint32_t sid = static_cast<uint32_t>(attempt * 2 - 1);
            ep.openStream(sid, std::chrono::milliseconds(500));
            ep.clientSendMessage(sid, "debit-account");
            ep.serverSendInitialHeaders(sid);
            out_headers_received = ep.snapshot(sid).initial_headers_sent;
            ep.cancelStream(sid, LabStatusCode::kUnavailable);
            return ep.snapshot(sid).final_status;
        });
    require(post_res.attempts == 1 && post_res.committed_on_headers &&
                post_res.final_status == LabStatusCode::kUnavailable,
            "post-header UNAVAILABLE commits and does not replay");

    std::cout << "[pre-header retry] attempts=" << pre_res.attempts
              << " status=" << labStatusName(pre_res.final_status)
              << " reply=" << pre_res.reply << "\n";
    std::cout << "[post-header commit] attempts=" << post_res.attempts
              << " committed_on_headers=" << (post_res.committed_on_headers ? 1 : 0)
              << " status=" << labStatusName(post_res.final_status) << "\n";
    std::cout << "PASS: Scenario 4 verified pre-header retry vs post-header commit on framed bidi streams.\n";
    return 0;
}

int runCancelWindowRecoveryScenario()
{
    std::cout << "=== Scenario 5: cancel_window_recovery ===\n";

    EndpointConfig cfg;
    cfg.initial_conn_window = 512;
    cfg.initial_stream_window = 64;
    cfg.max_frame_size = 32;
    cfg.window_announce_threshold = 48;
    const auto budget = std::chrono::milliseconds(1000);
    const std::string body(35, 'D');  // 加上 LPM 头，每条 40 B。

    // 每条慢流有 64 B 已发未读、96 B 尚未发送。取消后，下一条流必须仍能发送。
    BudgetedHttp2Endpoint ep(cfg);
    for (uint32_t id = 1; id <= 15; id += 2) {
        ep.openStream(id, budget);
        for (int i = 0; i < 4; ++i) {
            require(ep.serverSendMessage(id, body) == SendResult::kOk, "queue slow response");
            ep.pumpServerToClient();
        }
        require(ep.connSendWindow() == 448 && ep.snapshot(id).s2c_send_buf_bytes == 96,
                "only the 64 transmitted bytes consume connection credit");
        require(ep.cancelStream(id), "cancel slow stream");
        require(!ep.cancelStream(id), "repeated cancellation is a no-op");
        require(ep.connSendWindow() == cfg.initial_conn_window, "recover unread bytes exactly once");
    }
    ep.openStream(17, budget);
    require(ep.serverSendMessage(17, "ok") == SendResult::kOk, "queue healthy response");
    const size_t sent = ep.pumpServerToClient();
    std::string reply;
    require(sent == 7 && ep.clientConsumeWire(17, sent) == sent, "new stream transfers all 7 bytes");
    require(ep.clientPopMessage(17, reply) && reply == "ok", "new stream delivers a complete reply");

    // 两条流合计读满 48 B，连接已更新，但各自都没达到流窗口更新阈值。
    BudgetedHttp2Endpoint shared(cfg);
    for (uint32_t id : {1u, 3u}) {
        shared.openStream(id, budget);
        require(shared.serverSendMessage(id, body) == SendResult::kOk, "queue shared response");
    }
    require(shared.pumpServerToClient() == 80, "send 40 bytes per stream");
    require(shared.clientConsumeWire(1, 32) == 32, "read 32 bytes from stream 1");
    require(shared.clientConsumeWire(3, 16) == 16, "read 16 bytes from stream 3");
    require(shared.connSendWindow() == 480, "connection announces 48 bytes across two streams");
    require(shared.cancelStream(1) && shared.connSendWindow() == 488,
            "stream 3 still owns 24 unread bytes");
    require(shared.cancelStream(3) && shared.connSendWindow() == cfg.initial_conn_window,
            "do not return already announced bytes twice");

    // 低于阈值时取消，已读的 16 B 和未读的 24 B 都要归还，后续更新不能再计入这 16 B。
    shared.openStream(5, budget);
    require(shared.serverSendMessage(5, body) == SendResult::kOk, "queue 40 bytes on stream 5");
    require(shared.pumpServerToClient() == 40 && shared.clientConsumeWire(5, 16) == 16, "read below threshold");
    require(shared.cancelStream(5) && shared.connSendWindow() == cfg.initial_conn_window,
            "cancel flushes pending connection credit together with unread bytes");
    shared.openStream(7, budget);
    require(shared.serverSendMessage(7, std::string(43, 'E')) == SendResult::kOk, "queue 48 bytes on stream 7");
    require(shared.pumpServerToClient() == 48 && shared.clientConsumeWire(7, 48) == 48, "read at threshold");
    require(shared.connSendWindow() == cfg.initial_conn_window, "the next update counts only new bytes");

    std::cout << "[cancel window] cancelled=8 s17_sent=" << sent << "B reply=" << reply << "\n";
    std::cout << "PASS: Scenario 5 verified connection window recovery after cancellation.\n";
    return 0;
}

int runAllScenarios()
{
    if (runFramedHalfCloseHealthyScenario() != 0) {
        return 1;
    }
    if (runSlowReaderIsolationScenario() != 0) {
        return 1;
    }
    if (runDeadlineAndCancelScenario() != 0) {
        return 1;
    }
    if (runRetryCommitIntegrationScenario() != 0) {
        return 1;
    }
    if (runCancelWindowRecoveryScenario() != 0) {
        return 1;
    }
    std::cout << "ALL DAY 028 SCENARIOS PASSED\n";
    return 0;
}
