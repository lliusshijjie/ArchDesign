// session_manager.hpp
//
// 会话租约管理：创建、心跳续租、过期收集与显式关闭。

#pragma once

#include <map>
#include <vector>

#include "common.hpp"

namespace archdesign {

class SessionManager {
public:
    SessionId create_session(Ms timeout_ms, Ms now_ms);
    bool touch(SessionId session_id, Ms now_ms);
    bool is_active(SessionId session_id) const;
    std::vector<SessionId> collect_expired(Ms now_ms);
    bool close_session(SessionId session_id);

    std::size_t active_count() const;

private:
    struct SessionEntry {
        Ms timeout_ms = 0;
        Ms last_seen_ms = 0;
        bool active = true;
    };

    SessionId next_id_ = 1;
    std::map<SessionId, SessionEntry> sessions_;
};

}  // namespace archdesign
