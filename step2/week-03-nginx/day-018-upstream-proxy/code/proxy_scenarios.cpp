#include "proxy_scenarios.hpp"
#include "mock_upstreams.hpp"
#include "upstream_proxy.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <iostream>
#include <netinet/in.h>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

namespace {

struct ExchangeResult {
    ProxyOutcome outcome;
    std::string raw_response;
    bool client_saw_eof = false;
};

ExchangeResult invokeProxyOverSocketPair(const std::vector<UpstreamPeer>& peers,
                                         const ProxyPolicy& policy)
{
    ExchangeResult res;
    int sv[2] = {-1, -1};
    if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) != 0) {
        return res;
    }

    const std::string req = "GET /items/42 HTTP/1.1\r\nHost: proxy.local\r\n\r\n";
    std::size_t off = 0;
    while (off < req.size()) {
        const ssize_t n = ::send(sv[0], req.data() + off, req.size() - off, MSG_NOSIGNAL);
        if (n > 0) {
            off += static_cast<std::size_t>(n);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }

    res.outcome = runSingleProxyExchange(sv[1], peers, policy);
    ::shutdown(sv[1], SHUT_RDWR);
    ::close(sv[1]);

    char buf[1024];
    while (true) {
        const ssize_t n = ::recv(sv[0], buf, sizeof(buf), 0);
        if (n > 0) {
            res.raw_response.append(buf, static_cast<std::size_t>(n));
        } else if (n == 0) {
            res.client_saw_eof = true;
            break;
        } else if (errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
    ::close(sv[0]);
    return res;
}

bool contains(const std::string& hay, const std::string& needle)
{
    return hay.find(needle) != std::string::npos;
}

} // namespace

int runConnectRefusedScenario()
{
    std::cout << "=== Scenario 1: connect_refused_and_failover ===\n";
    const std::uint16_t dead_port = reserveClosedLoopbackPort();
    if (dead_port == 0) {
        std::cerr << "FAIL: failed to reserve closed loopback port\n";
        return 1;
    }

    // Part A: single dead peer -> fail in upstream_connect with 502.
    ProxyPolicy single_policy;
    single_policy.retry_on_error = true;
    const ExchangeResult res_a = invokeProxyOverSocketPair(
        {{"dead-peer", dead_port}}, single_policy);

    std::cout << "[single closed port] status=" << res_a.outcome.http_status
              << " ended_layer=" << res_a.outcome.ended_layer
              << " attempts=" << res_a.outcome.attempts
              << " header_sent=" << res_a.outcome.header_sent
              << " err=" << res_a.outcome.last_error << "\n";

    if (res_a.outcome.http_status != 502 ||
        res_a.outcome.ended_layer != "upstream_connect" ||
        res_a.outcome.attempts != 1 ||
        res_a.outcome.header_sent ||
        !contains(res_a.raw_response, "HTTP/1.1 502 Bad Gateway")) {
        std::cerr << "FAIL: expected 502 in upstream_connect on closed port\n";
        return 1;
    }

    // Part B: [dead_port, healthy_backend] -> proxy_next_upstream recovers before header_sent.
    MockUpstreamServer healthy_backend(MockUpstreamMode::kHealthy, "healthy_peer_v2");
    if (!healthy_backend.start()) {
        std::cerr << "FAIL: failed to start healthy mock upstream\n";
        return 1;
    }

    const ExchangeResult res_b = invokeProxyOverSocketPair(
        {{"dead-peer", dead_port}, {"healthy-peer", healthy_backend.port()}},
        single_policy);

    std::cout << "[next_upstream failover] status=" << res_b.outcome.http_status
              << " ended_layer=" << res_b.outcome.ended_layer
              << " attempts=" << res_b.outcome.attempts
              << " selected=" << res_b.outcome.selected_peer
              << " body_bytes=" << res_b.outcome.body_bytes_forwarded << "\n";

    healthy_backend.stop();

    if (res_b.outcome.http_status != 200 ||
        res_b.outcome.ended_layer != "completed" ||
        res_b.outcome.attempts != 2 ||
        res_b.outcome.selected_peer != "healthy-peer" ||
        !contains(res_b.raw_response, "healthy_peer_v2")) {
        std::cerr << "FAIL: failover to healthy second upstream failed\n";
        return 1;
    }

    std::cout << "PASS: Scenario 1 verified upstream_connect 502 and pre-header next_upstream failover.\n";
    return 0;
}

int runHeaderTimeoutScenario()
{
    std::cout << "=== Scenario 2: header_read_timeout_504 ===\n";
    MockUpstreamServer stall_header(MockUpstreamMode::kHangBeforeHeader, "");
    if (!stall_header.start()) {
        std::cerr << "FAIL: failed to start kHangBeforeHeader upstream\n";
        return 1;
    }

    ProxyPolicy policy;
    policy.read_timeout_ms = 150;
    policy.retry_on_timeout = true;

    const ExchangeResult res = invokeProxyOverSocketPair(
        {{"hang-before-header", stall_header.port()}}, policy);

    stall_header.stop();

    std::cout << "[header timeout] status=" << res.outcome.http_status
              << " ended_layer=" << res.outcome.ended_layer
              << " header_sent=" << res.outcome.header_sent
              << " attempts=" << res.outcome.attempts
              << " err=" << res.outcome.last_error << "\n";

    if (res.outcome.http_status != 504 ||
        res.outcome.ended_layer != "upstream_read_header" ||
        res.outcome.header_sent ||
        res.outcome.attempts != 1 ||
        !contains(res.raw_response, "HTTP/1.1 504 Gateway Timeout")) {
        std::cerr << "FAIL: expected 504 in upstream_read_header when header stalled\n";
        return 1;
    }

    std::cout << "PASS: Scenario 2 verified 504 Gateway Timeout converged in upstream_read_header.\n";
    return 0;
}

int runBodyTimeoutScenario()
{
    std::cout << "=== Scenario 3: mid_body_timeout_post_header ===\n";
    MockUpstreamServer stall_body(MockUpstreamMode::kHangMidBody, "");
    MockUpstreamServer backup(MockUpstreamMode::kHealthy, "SHOULD_NOT_BE_CALLED");
    if (!stall_body.start() || !backup.start()) {
        std::cerr << "FAIL: failed to start mock upstreams\n";
        return 1;
    }

    ProxyPolicy policy;
    policy.read_timeout_ms = 150;
    policy.retry_on_timeout = true;

    const ExchangeResult res = invokeProxyOverSocketPair(
        {{"hang-mid-body", stall_body.port()}, {"backup-peer", backup.port()}},
        policy);

    const int backup_calls = backup.acceptedConnections();
    stall_body.stop();
    backup.stop();

    std::cout << "[mid-body timeout] http_status=" << res.outcome.http_status
              << " ended_layer=" << res.outcome.ended_layer
              << " header_sent=" << res.outcome.header_sent
              << " attempts=" << res.outcome.attempts
              << " backup_calls=" << backup_calls
              << " body_bytes=" << res.outcome.body_bytes_forwarded
              << " client_saw_eof=" << res.client_saw_eof << "\n";

    if (res.outcome.http_status != 200 ||
        res.outcome.ended_layer != "upstream_read_body" ||
        !res.outcome.header_sent ||
        res.outcome.attempts != 1 ||
        backup_calls != 0 ||
        !res.outcome.retried_after_header_blocked ||
        res.outcome.body_bytes_forwarded != 16 ||
        !res.client_saw_eof ||
        !contains(res.raw_response, "HTTP/1.1 200 OK") ||
        !contains(res.raw_response, "PARTIAL_16_BYTES") ||
        contains(res.raw_response, "504 Gateway Timeout")) {
        std::cerr << "FAIL: post-header body timeout contract violated\n";
        return 1;
    }

    std::cout << "PASS: Scenario 3 verified post-header boundary blocks next_upstream and closes stream cleanly.\n";
    return 0;
}

int runAllScenarios()
{
    if (runConnectRefusedScenario() != 0) {
        return 1;
    }
    if (runHeaderTimeoutScenario() != 0) {
        return 1;
    }
    if (runBodyTimeoutScenario() != 0) {
        return 1;
    }
    return 0;
}
