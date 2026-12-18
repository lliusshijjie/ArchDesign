#include "half_close_scenarios.hpp"
#include "half_close_stream.hpp"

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

void printWireLog(const std::vector<WireFrameRecord>& log)
{
    for (const auto& f : log) {
        std::cout << "  #" << f.seq << " " << wireFrameKindName(f.kind)
                  << " end_stream=" << (f.end_stream ? 1 : 0)
                  << " [" << f.summary << "]\n";
    }
}

}  // namespace

int runClientHalfCloseDrainScenario()
{
    std::cout << "=== Scenario 1: client_half_close_drain_responses ===\n";

    HalfCloseChannel ch(1);
    require(ch.clientOpen({{"x-client-id", "gw-1"}}), "clientOpen");
    require(ch.clientWrite("10") && ch.clientWrite("20") && ch.clientWrite("30"), "client writes 3 items");
    require(ch.clientWritesDone(), "client calls StartWritesDone()");
    require(ch.clientState() == StreamState::kHalfClosedLocal &&
                ch.serverState() == StreamState::kHalfClosedRemote,
            "states transition to HALF_CLOSED_LOCAL / HALF_CLOSED_REMOTE");

    // 半关闭后再写必须被拒绝，但下行读取通道完全不受影响。
    require(!ch.clientWrite("40"), "write after StartWritesDone rejected");

    int sum = 0;
    int count = 0;
    std::string req;
    while (ch.serverRead(req)) {
        sum += std::stoi(req);
        ++count;
    }
    require(count == 3 && sum == 60, "server read all 3 items before seeing EOF");

    // 客户端已经停写，服务端仍在 HALF_CLOSED_REMOTE 状态下发初始头、3 条汇总消息和最终状态。
    require(ch.serverSendInitialMetadata({{"x-worker", "node-a"}}), "server initial metadata");
    require(ch.serverWrite("count=3"), "server post-half-close write 1");
    require(ch.serverWrite("sum=60"), "server post-half-close write 2");
    require(ch.serverWrite("done"), "server post-half-close write 3");
    require(ch.serverFinish(GrpcStatus{GrpcStatusCode::kOk, ""}, {{"x-checksum", "60"}}),
            "server Finish(OK)");
    require(!ch.serverWrite("too-late"), "server write after Finish rejected");

    std::vector<std::string> replies;
    std::string resp;
    while (ch.clientRead(resp)) {
        replies.push_back(resp);
    }
    const std::vector<std::string> expected{"count=3", "sum=60", "done"};
    require(replies == expected, "client drained all 3 post-half-close server replies");

    GrpcStatus status;
    Metadata trailing;
    require(ch.clientFinishStatus(status, trailing), "client receives trailing status after EOF");
    require(status.code == GrpcStatusCode::kOk && trailing["x-checksum"] == "60",
            "final status OK and trailing metadata preserved");
    require(!ch.trailersOnly() && ch.clientState() == StreamState::kClosed, "closed non-trailers-only");

    printWireLog(ch.wireLog());
    std::cout << "PASS: Scenario 1 verified HALF_CLOSED_LOCAL drain and final TRAILING HEADERS.\n";
    return 0;
}

int runTrailersOnlyRejectionScenario()
{
    std::cout << "=== Scenario 2: trailers_only_rejection ===\n";

    HalfCloseChannel ch(3);
    require(ch.clientOpen({{"x-client-id", "anon"}}), "clientOpen without auth token");
    require(ch.clientWrite("secret-op"), "client sends payload");

    // 鉴权拦截器直接拒绝：不发初始响应头也不发任何 DATA，单帧 TRAILING HEADERS(END_STREAM) 收口。
    const bool has_auth = (ch.requestMetadata().find("authorization") != ch.requestMetadata().end());
    require(!has_auth, "auth header missing");
    require(ch.serverFinish(GrpcStatus{GrpcStatusCode::kUnauthenticated, "missing token"},
                            {{"x-auth-realm", "orders"}}),
            "server rejects via Trailers-Only");

    std::string resp;
    require(!ch.clientRead(resp), "Trailers-Only has 0 response DATA messages");
    GrpcStatus status;
    Metadata trailing;
    require(ch.clientFinishStatus(status, trailing), "client receives Trailers-Only status");
    require(ch.trailersOnly(), "marked as Trailers-Only");
    require(status.code == GrpcStatusCode::kUnauthenticated && status.message == "missing token",
            "UNAUTHENTICATED status and message match");
    require(trailing["x-auth-realm"] == "orders", "trailing metadata intact");

    size_t server_data_frames = 0;
    for (const auto& f : ch.wireLog()) {
        if (f.kind == WireFrameKind::kServerData) {
            ++server_data_frames;
        }
    }
    require(server_data_frames == 0, "zero server DATA frames in Trailers-Only");

    printWireLog(ch.wireLog());
    std::cout << "PASS: Scenario 2 verified gRPC Trailers-Only fast rejection.\n";
    return 0;
}

int runEarlyServerFinishScenario()
{
    std::cout << "=== Scenario 3: early_server_finish_and_wire_order ===\n";

    HalfCloseChannel ch(5);
    require(ch.clientOpen({{"x-mode", "strict"}}), "clientOpen");
    require(ch.clientWrite("item-1"), "client sends item-1");

    std::string req;
    require(ch.serverRead(req) && req == "item-1", "server reads item-1");
    require(ch.serverWrite("partial-ack:item-1"), "server sends partial ack");

    // 服务端不等客户端半关闭就提前 Finish(FAILED_PRECONDITION)。
    require(ch.serverFinish(GrpcStatus{GrpcStatusCode::kFailedPrecondition, "batch limit hit"},
                            {{"x-processed", "1"}}),
            "server finishes early");

    // 客户端试图继续写入失败；但在读到终态前，必须能先读出之前排队的 partial-ack。
    require(!ch.clientWrite("item-2"), "subsequent client write fails after early server Finish");

    GrpcStatus premature_status;
    Metadata premature_trailing;
    require(!ch.clientFinishStatus(premature_status, premature_trailing),
            "client must drain queued DATA before observing final status");

    std::string reply;
    require(ch.clientRead(reply) && reply == "partial-ack:item-1", "queued partial reply drained");
    require(!ch.clientRead(reply), "then client observes EOF");

    GrpcStatus final_status;
    Metadata trailing;
    require(ch.clientFinishStatus(final_status, trailing), "final status available after drain");
    require(final_status.code == GrpcStatusCode::kFailedPrecondition &&
                trailing["x-processed"] == "1",
            "FAILED_PRECONDITION + trailing metadata match");
    require(!ch.wireLog().empty() &&
                ch.wireLog().back().kind == WireFrameKind::kServerTrailingHeadersEndStream,
            "wire stream ends with TRAILING_HEADERS(END_STREAM)");

    printWireLog(ch.wireLog());
    std::cout << "PASS: Scenario 3 verified early server Finish, client drain order, and wire termination.\n";
    return 0;
}

int runAllScenarios()
{
    if (runClientHalfCloseDrainScenario() != 0) {
        return 1;
    }
    if (runTrailersOnlyRejectionScenario() != 0) {
        return 1;
    }
    if (runEarlyServerFinishScenario() != 0) {
        return 1;
    }
    std::cout << "ALL DAY 024 SCENARIOS PASSED\n";
    return 0;
}
