#include "phase_engine.hpp"

#include <array>

void PhaseEngine::registerHandler(PhaseId phase, std::string name, PhaseHandlerFn fn)
{
    compiled_ = false;
    if (phase == PhaseId::kLog) {
        log_handlers_.push_back({phase, std::move(name), std::move(fn)});
        return;
    }
    registered_[phase].push_back({phase, std::move(name), std::move(fn)});
}

void PhaseEngine::compile()
{
    entries_.clear();

    const std::array<PhaseId, 10> order = {
        PhaseId::kPostRead,
        PhaseId::kServerRewrite,
        PhaseId::kFindConfig,
        PhaseId::kRewrite,
        PhaseId::kPostRewrite,
        PhaseId::kPreAccess,
        PhaseId::kAccess,
        PhaseId::kPostAccess,
        PhaseId::kPreContent,
        PhaseId::kContent
    };

    std::array<std::size_t, 10> phase_offsets{};
    std::array<std::size_t, 10> phase_counts{};

    for (std::size_t i = 0; i < order.size(); ++i) {
        const PhaseId pid = order[i];
        phase_offsets[i] = entries_.size();

        if (pid == PhaseId::kFindConfig) {
            CompiledPhaseEntry e;
            e.phase = pid;
            e.name = "core_find_config";
            e.checker = [this](HttpRequest& r, const CompiledPhaseEntry& entry) {
                return findConfigChecker(r, entry);
            };
            entries_.push_back(std::move(e));
            phase_counts[i] = 1;
            continue;
        }

        if (pid == PhaseId::kPostAccess) {
            CompiledPhaseEntry e;
            e.phase = pid;
            e.name = "core_post_access";
            e.checker = [this](HttpRequest& r, const CompiledPhaseEntry& entry) {
                return postAccessChecker(r, entry);
            };
            entries_.push_back(std::move(e));
            phase_counts[i] = 1;
            continue;
        }

        const auto it = registered_.find(pid);
        if (it == registered_.end()) {
            phase_counts[i] = 0;
            continue;
        }

        for (const auto& h : it->second) {
            CompiledPhaseEntry e;
            e.phase = pid;
            e.name = h.name;
            e.handler = h.fn;
            if (pid == PhaseId::kAccess) {
                e.checker = [this](HttpRequest& r, const CompiledPhaseEntry& entry) {
                    return accessChecker(r, entry);
                };
            } else if (pid == PhaseId::kContent) {
                e.checker = [this](HttpRequest& r, const CompiledPhaseEntry& entry) {
                    return contentChecker(r, entry);
                };
            } else {
                e.checker = [this](HttpRequest& r, const CompiledPhaseEntry& entry) {
                    return genericChecker(r, entry);
                };
            }
            entries_.push_back(std::move(e));
        }
        phase_counts[i] = it->second.size();
    }

    // Precompute `next` index pointing to the first handler of the following non-empty phase
    // (for ACCESS, NGINX skips POST_ACCESS when satisfy any wins -> next points past POST_ACCESS).
    for (std::size_t i = 0; i < order.size(); ++i) {
        if (phase_counts[i] == 0) {
            continue;
        }
        std::size_t next_idx = entries_.size();
        const std::size_t start_search = (order[i] == PhaseId::kAccess) ? (i + 2) : (i + 1);
        for (std::size_t j = start_search; j < order.size(); ++j) {
            if (phase_counts[j] > 0) {
                next_idx = phase_offsets[j];
                break;
            }
        }
        for (std::size_t k = 0; k < phase_counts[i]; ++k) {
            entries_[phase_offsets[i] + k].next = next_idx;
        }
    }

    compiled_ = true;
}

void PhaseEngine::runPhases(HttpRequest& req)
{
    if (!compiled_) {
        compile();
    }
    if (req.finalized) {
        return;
    }

    while (req.phase_handler < entries_.size()) {
        const CompiledPhaseEntry& entry = entries_[req.phase_handler];
        const CheckerAction action = entry.checker(req, entry);
        if (action == CheckerAction::kYield || action == CheckerAction::kStop) {
            return;
        }
    }

    if (!req.finalized) {
        finalizeRequest(req, 404);
    }
}

void PhaseEngine::finalizeRequest(HttpRequest& req, int status_code)
{
    if (req.finalized) {
        return;
    }
    req.status_code = status_code;
    req.finalized = true;

    for (const auto& h : log_handlers_) {
        ++req.log_calls;
        const HandlerResult res = h.fn(req);
        (void)res;
        recordTrace(req, PhaseId::kLog, h.name, "finalized=" + std::to_string(status_code));
    }
}

CheckerAction PhaseEngine::genericChecker(HttpRequest& req, const CompiledPhaseEntry& entry)
{
    const HandlerResult res = entry.handler(req);
    if (res.rc == PhaseRc::kOk) {
        recordTrace(req, entry.phase, entry.name, "OK -> jump next=" + std::to_string(entry.next));
        req.phase_handler = entry.next;
        return CheckerAction::kContinue;
    }
    if (res.rc == PhaseRc::kDeclined) {
        recordTrace(req, entry.phase, entry.name, "DECLINED -> step next");
        ++req.phase_handler;
        return CheckerAction::kContinue;
    }
    if (res.rc == PhaseRc::kAgain || res.rc == PhaseRc::kDone) {
        recordTrace(req, entry.phase, entry.name, "AGAIN/DONE -> yield at idx=" + std::to_string(req.phase_handler));
        return CheckerAction::kYield;
    }

    const int status = res.http_status > 0 ? res.http_status : 500;
    recordTrace(req, entry.phase, entry.name, "ERROR/STATUS=" + std::to_string(status));
    finalizeRequest(req, status);
    return CheckerAction::kStop;
}

CheckerAction PhaseEngine::findConfigChecker(HttpRequest& req, const CompiledPhaseEntry& entry)
{
    recordTrace(req, entry.phase, entry.name, "matched uri=" + req.uri);
    req.phase_handler = entry.next;
    return CheckerAction::kContinue;
}

CheckerAction PhaseEngine::accessChecker(HttpRequest& req, const CompiledPhaseEntry& entry)
{
    const HandlerResult res = entry.handler(req);
    if (res.rc == PhaseRc::kAgain || res.rc == PhaseRc::kDone) {
        recordTrace(req, entry.phase, entry.name, "AGAIN -> yield at idx=" + std::to_string(req.phase_handler));
        return CheckerAction::kYield;
    }
    if (res.rc == PhaseRc::kDeclined) {
        recordTrace(req, entry.phase, entry.name, "DECLINED -> next access handler");
        ++req.phase_handler;
        return CheckerAction::kContinue;
    }

    if (res.rc == PhaseRc::kOk) {
        if (req.satisfy == SatisfyMode::kAll) {
            recordTrace(req, entry.phase, entry.name, "OK (satisfy all) -> continue access");
            ++req.phase_handler;
            return CheckerAction::kContinue;
        }
        req.access_code = 0;
        recordTrace(req, entry.phase, entry.name, "OK (satisfy any) -> jump next=" + std::to_string(entry.next));
        req.phase_handler = entry.next;
        return CheckerAction::kContinue;
    }

    if (res.rc == PhaseRc::kHttpStatus && (res.http_status == 403 || res.http_status == 401)) {
        if (req.satisfy == SatisfyMode::kAny) {
            if (req.access_code == 0) {
                req.access_code = res.http_status;
            }
            recordTrace(req, entry.phase, entry.name,
                        "DENY(" + std::to_string(res.http_status) + ", satisfy any) -> keep trying");
            ++req.phase_handler;
            return CheckerAction::kContinue;
        }
        recordTrace(req, entry.phase, entry.name,
                    "DENY(" + std::to_string(res.http_status) + ", satisfy all) -> finalize");
        finalizeRequest(req, res.http_status);
        return CheckerAction::kStop;
    }

    const int status = res.http_status > 0 ? res.http_status : 500;
    recordTrace(req, entry.phase, entry.name, "ERROR=" + std::to_string(status));
    finalizeRequest(req, status);
    return CheckerAction::kStop;
}

CheckerAction PhaseEngine::postAccessChecker(HttpRequest& req, const CompiledPhaseEntry& entry)
{
    if (req.access_code != 0) {
        recordTrace(req, entry.phase, entry.name,
                    "POST_ACCESS finalize access_code=" + std::to_string(req.access_code));
        finalizeRequest(req, req.access_code);
        return CheckerAction::kStop;
    }
    recordTrace(req, entry.phase, entry.name, "POST_ACCESS ok -> advance");
    req.phase_handler = entry.next;
    return CheckerAction::kContinue;
}

CheckerAction PhaseEngine::contentChecker(HttpRequest& req, const CompiledPhaseEntry& entry)
{
    const HandlerResult res = entry.handler(req);
    if (res.rc == PhaseRc::kAgain || res.rc == PhaseRc::kDone) {
        recordTrace(req, entry.phase, entry.name, "AGAIN -> yield at content");
        return CheckerAction::kYield;
    }
    if (res.rc == PhaseRc::kDeclined) {
        recordTrace(req, entry.phase, entry.name, "DECLINED -> next content handler");
        ++req.phase_handler;
        return CheckerAction::kContinue;
    }

    const int status = (res.rc == PhaseRc::kOk) ? 200 : (res.http_status > 0 ? res.http_status : 500);
    recordTrace(req, entry.phase, entry.name, "CONTENT finalize=" + std::to_string(status));
    finalizeRequest(req, status);
    return CheckerAction::kStop;
}

void PhaseEngine::recordTrace(HttpRequest& req, PhaseId phase, const std::string& name, const std::string& action)
{
    req.trace.push_back({phase, name, action});
}
