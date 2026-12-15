#pragma once

#include "proxy_config.hpp"
#include "spill_file.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>

enum class ConnStage {
    kReadClientReq,
    kConnectUpstream,
    kSendUpstreamReq,
    kReadUpstreamHeader,
    kPipeStream,
    kFlushDirectResponse
};

struct ProxyConn {
    explicit ProxyConn(int client, std::size_t max_spill);

    int client_fd = -1;
    int upstream_fd = -1;
    ConnStage stage = ConnStage::kReadClientReq;
    std::string req_buf;
    std::size_t up_send_off = 0;
    std::string up_hdr_buf;
    bool header_sent = false;
    bool upstream_eof = false;
    bool upstream_paused = false;
    std::string direct_resp;
    std::size_t direct_off = 0;
    std::deque<std::string> body_queue;
    std::string in_flight_out;
    std::size_t in_flight_off = 0;
    std::size_t queue_bytes = 0;
    LazySpillFile spill;
};

struct EpollHooks {
    std::function<bool(int, std::uint32_t)> add_fd;
    std::function<bool(int, std::uint32_t)> mod_fd;
    std::function<void(int, const std::shared_ptr<ProxyConn>&)> register_fd;
    std::function<void(const std::shared_ptr<ProxyConn>&)> close_upstream;
    std::function<void(const std::shared_ptr<ProxyConn>&)> remove_conn;
};

class ProxySessionOps {
public:
    ProxySessionOps(std::uint32_t generation, ProxyConfig config, EpollHooks hooks);

    void handleClientFd(const std::shared_ptr<ProxyConn>& conn, std::uint32_t events);
    void handleUpstreamFd(const std::shared_ptr<ProxyConn>& conn, std::uint32_t events);

private:
    static constexpr std::size_t kChunkSize = 4096;

    void startDirectError(const std::shared_ptr<ProxyConn>& conn,
                          int status,
                          const std::string& reason,
                          const std::string& body);
    void flushDirect(const std::shared_ptr<ProxyConn>& conn);
    void startUpstreamConnect(const std::shared_ptr<ProxyConn>& conn);
    void sendUpstreamReq(const std::shared_ptr<ProxyConn>& conn);
    bool canBufferMoreUpstream(const ProxyConn& conn) const;
    bool spillOldestBodyChunk(ProxyConn& conn);
    void readUpstreamData(const std::shared_ptr<ProxyConn>& conn);
    void drainToClient(const std::shared_ptr<ProxyConn>& conn);
    void resumeUpstreamIfReady(const std::shared_ptr<ProxyConn>& conn);

    std::uint32_t gen_ = 0;
    ProxyConfig cfg_;
    EpollHooks hooks_;
};
