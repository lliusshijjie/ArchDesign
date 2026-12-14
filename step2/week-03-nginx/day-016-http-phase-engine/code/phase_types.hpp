#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

enum class PhaseId {
    kPostRead = 0,
    kServerRewrite = 1,
    kFindConfig = 2,
    kRewrite = 3,
    kPostRewrite = 4,
    kPreAccess = 5,
    kAccess = 6,
    kPostAccess = 7,
    kPreContent = 8,
    kContent = 9,
    kLog = 10
};

inline const char* phaseName(PhaseId id)
{
    switch (id) {
        case PhaseId::kPostRead: return "POST_READ";
        case PhaseId::kServerRewrite: return "SERVER_REWRITE";
        case PhaseId::kFindConfig: return "FIND_CONFIG";
        case PhaseId::kRewrite: return "REWRITE";
        case PhaseId::kPostRewrite: return "POST_REWRITE";
        case PhaseId::kPreAccess: return "PREACCESS";
        case PhaseId::kAccess: return "ACCESS";
        case PhaseId::kPostAccess: return "POST_ACCESS";
        case PhaseId::kPreContent: return "PRECONTENT";
        case PhaseId::kContent: return "CONTENT";
        case PhaseId::kLog: return "LOG";
    }
    return "UNKNOWN";
}

enum class PhaseRc {
    kOk,
    kDeclined,
    kAgain,
    kDone,
    kHttpStatus,
    kError
};

struct HandlerResult {
    PhaseRc rc = PhaseRc::kDeclined;
    int http_status = 0;

    static HandlerResult ok(int status = 0) { return {PhaseRc::kOk, status}; }
    static HandlerResult declined() { return {PhaseRc::kDeclined, 0}; }
    static HandlerResult again() { return {PhaseRc::kAgain, 0}; }
    static HandlerResult done() { return {PhaseRc::kDone, 0}; }
    static HandlerResult status(int code) { return {PhaseRc::kHttpStatus, code}; }
    static HandlerResult error() { return {PhaseRc::kError, 500}; }
};

enum class SatisfyMode {
    kAll,
    kAny
};

enum class AsyncWaitState {
    kInit,
    kWaiting,
    kReady,
    kDenied
};

struct TraceEvent {
    PhaseId phase;
    std::string handler_name;
    std::string action;
};

struct HttpRequest {
    std::string id;
    std::string uri;
    std::string client_ip;
    std::string auth_token;
    SatisfyMode satisfy = SatisfyMode::kAll;
    bool ip_allowed = true;
    bool token_valid = true;

    std::size_t phase_handler = 0;
    int access_code = 0;
    int status_code = 0;
    bool finalized = false;
    int log_calls = 0;
    std::string response_body;

    AsyncWaitState limit_state = AsyncWaitState::kInit;
    AsyncWaitState auth_state = AsyncWaitState::kInit;

    std::function<void()> write_event_handler;
    std::vector<TraceEvent> trace;
};
