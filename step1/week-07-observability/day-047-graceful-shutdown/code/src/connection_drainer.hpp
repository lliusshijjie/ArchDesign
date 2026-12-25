// connection_drainer.hpp
//
// Keep-alive 连接与在途请求跟踪：空闲立即关闭、活跃响应后关闭、超时中止慢请求。

#pragma once

#include <cstdint>
#include <map>

#include "common.hpp"

namespace archdesign {

class ConnectionDrainer {
public:
    ConnId open_connection(bool keep_alive);
    ReqId start_request(ConnId conn_id, Ms now_ms);
    bool finish_request(ReqId req_id, bool drain_active);

    std::uint64_t close_idle_connections();
    std::uint64_t abort_remaining();

    std::size_t in_flight_count() const;
    std::size_t open_connection_count() const;
    bool is_connection_closed(ConnId conn_id) const;
    bool is_request_aborted(ReqId req_id) const;

private:
    struct Connection {
        bool keep_alive = true;
        bool closed = false;
        int active_requests = 0;
    };

    struct Request {
        ConnId conn_id = 0;
        Ms started_ms = 0;
        bool completed = false;
        bool aborted = false;
    };

    ConnId next_conn_id_ = 1;
    ReqId next_req_id_ = 1;
    std::map<ConnId, Connection> conns_;
    std::map<ReqId, Request> reqs_;
};

}  // namespace archdesign
