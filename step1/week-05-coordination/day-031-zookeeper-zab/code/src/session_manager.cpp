#include "session_manager.hpp"

#include <algorithm>

namespace archdesign {

SessionId SessionManager::create_session(Ms timeout_ms, Ms now_ms) {
    const SessionId id = next_id_++;
    sessions_[id] = SessionEntry{std::max<Ms>(1, timeout_ms), now_ms, true};
    return id;
}

bool SessionManager::touch(SessionId session_id, Ms now_ms) {
    auto it = sessions_.find(session_id);
    if (it == sessions_.end() || !it->second.active) return false;
    it->second.last_seen_ms = std::max(it->second.last_seen_ms, now_ms);
    return true;
}

bool SessionManager::is_active(SessionId session_id) const {
    auto it = sessions_.find(session_id);
    return it != sessions_.end() && it->second.active;
}

std::vector<SessionId> SessionManager::collect_expired(Ms now_ms) {
    std::vector<SessionId> expired;
    for (auto& [id, entry] : sessions_) {
        if (!entry.active) continue;
        if (now_ms - entry.last_seen_ms >= entry.timeout_ms) {
            entry.active = false;
            expired.push_back(id);
        }
    }
    return expired;
}

bool SessionManager::close_session(SessionId session_id) {
    auto it = sessions_.find(session_id);
    if (it == sessions_.end() || !it->second.active) return false;
    it->second.active = false;
    return true;
}

std::size_t SessionManager::active_count() const {
    std::size_t count = 0;
    for (const auto& [id, entry] : sessions_) {
        if (entry.active) ++count;
    }
    return count;
}

}  // namespace archdesign
