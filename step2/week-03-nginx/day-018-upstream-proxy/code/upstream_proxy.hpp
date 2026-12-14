#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct UpstreamPeer {
    std::string name;
    std::uint16_t port = 0;
};

struct ProxyPolicy {
    int connect_timeout_ms = 200;
    int send_timeout_ms = 200;
    int read_timeout_ms = 200;
    bool retry_on_error = true;
    bool retry_on_timeout = true;
};

struct ProxyOutcome {
    int http_status = 0;
    std::string ended_layer;
    std::string last_error;
    std::string selected_peer;
    int attempts = 0;
    bool header_sent = false;
    bool retried_after_header_blocked = false;
    std::size_t body_bytes_forwarded = 0;
};

enum class UpstreamState {
    kConnecting,
    kSendingRequest,
    kReadingHeader,
    kStreamingBody,
    kDone,
    kFailed
};

ProxyOutcome runSingleProxyExchange(int downstream_fd,
                                    const std::vector<UpstreamPeer>& peers,
                                    const ProxyPolicy& policy);
