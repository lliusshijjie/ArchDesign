#pragma once

#include "phase_types.hpp"

#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <vector>

using PhaseHandlerFn = std::function<HandlerResult(HttpRequest&)>;

enum class CheckerAction {
    kContinue,
    kYield,
    kStop
};

struct RegisteredHandler {
    PhaseId phase;
    std::string name;
    PhaseHandlerFn fn;
};

struct CompiledPhaseEntry {
    PhaseId phase;
    std::string name;
    std::function<CheckerAction(HttpRequest&, const CompiledPhaseEntry&)> checker;
    PhaseHandlerFn handler;
    std::size_t next = 0;
};

class PhaseEngine {
public:
    void registerHandler(PhaseId phase, std::string name, PhaseHandlerFn fn);
    void compile();

    void runPhases(HttpRequest& req);
    void finalizeRequest(HttpRequest& req, int status_code);

    const std::vector<CompiledPhaseEntry>& entries() const { return entries_; }

private:
    CheckerAction genericChecker(HttpRequest& req, const CompiledPhaseEntry& entry);
    CheckerAction findConfigChecker(HttpRequest& req, const CompiledPhaseEntry& entry);
    CheckerAction accessChecker(HttpRequest& req, const CompiledPhaseEntry& entry);
    CheckerAction postAccessChecker(HttpRequest& req, const CompiledPhaseEntry& entry);
    CheckerAction contentChecker(HttpRequest& req, const CompiledPhaseEntry& entry);

    void recordTrace(HttpRequest& req, PhaseId phase, const std::string& name, const std::string& action);

    std::map<PhaseId, std::vector<RegisteredHandler>> registered_;
    std::vector<CompiledPhaseEntry> entries_;
    std::vector<RegisteredHandler> log_handlers_;
    bool compiled_ = false;
};
