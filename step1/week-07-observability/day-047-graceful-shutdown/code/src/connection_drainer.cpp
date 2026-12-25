#include "connection_drainer.hpp"

namespace archdesign {

ConnId ConnectionDrainer::open_connection(bool keep_alive) {
    const ConnId id = next_conn_id_++;
    conns_[id] = Connection{keep_alive, false, 0};
    return id;
}

ReqId ConnectionDrainer::start_request(ConnId conn_id, Ms now_ms) {
    auto it = conns_.find(conn_id);
    if (it == conns_.end() || it->second.closed) return 0;
    const ReqId rid = next_req_id_++;
    ++it->second.active_requests;
    reqs_[rid] = Request{conn_id, now_ms, false, false};
    return rid;
}

bool ConnectionDrainer::finish_request(ReqId req_id, bool drain_active) {
    auto it = reqs_.find(req_id);
    if (it == reqs_.end() || it->second.completed || it->second.aborted) return false;
    it->second.completed = true;
    auto cit = conns_.find(it->second.conn_id);
    if (cit != conns_.end()) {
        if (cit->second.active_requests > 0) --cit->second.active_requests;
        if (cit->second.active_requests == 0 && (drain_active || !cit->second.keep_alive)) {
            cit->second.closed = true;
        }
    }
    return true;
}

std::uint64_t ConnectionDrainer::close_idle_connections() {
    std::uint64_t closed = 0;
    for (auto& [id, conn] : conns_) {
        if (!conn.closed && conn.active_requests == 0) {
            conn.closed = true;
            ++closed;
        }
    }
    return closed;
}

std::uint64_t ConnectionDrainer::abort_remaining() {
    std::uint64_t aborted = 0;
    for (auto& [rid, req] : reqs_) {
        if (!req.completed && !req.aborted) {
            req.aborted = true;
            ++aborted;
        }
    }
    for (auto& [cid, conn] : conns_) {
        conn.active_requests = 0;
        conn.closed = true;
    }
    return aborted;
}

std::size_t ConnectionDrainer::in_flight_count() const {
    std::size_t count = 0;
    for (const auto& [rid, req] : reqs_) {
        if (!req.completed && !req.aborted) ++count;
    }
    return count;
}

std::size_t ConnectionDrainer::open_connection_count() const {
    std::size_t count = 0;
    for (const auto& [cid, conn] : conns_) {
        if (!conn.closed) ++count;
    }
    return count;
}

bool ConnectionDrainer::is_connection_closed(ConnId conn_id) const {
    auto it = conns_.find(conn_id);
    return it == conns_.end() || it->second.closed;
}

bool ConnectionDrainer::is_request_aborted(ReqId req_id) const {
    auto it = reqs_.find(req_id);
    return it != reqs_.end() && it->second.aborted;
}

}  // namespace archdesign
