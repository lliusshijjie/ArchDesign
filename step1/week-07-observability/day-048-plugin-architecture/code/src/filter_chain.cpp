#include "filter_chain.hpp"

#include <algorithm>
#include <utility>

namespace archdesign {

void FilterChain::add(PluginDescriptor desc, std::unique_ptr<HttpFilter> filter) {
    nodes_.push_back(Node{std::move(desc), std::move(filter), true});
    sort_nodes();
}

bool FilterChain::set_enabled(const std::string& name, bool enabled) {
    for (auto& n : nodes_) {
        if (n.desc.name == name) {
            n.enabled = enabled;
            return true;
        }
    }
    return false;
}

bool FilterChain::replace(const std::string& name, PluginDescriptor desc,
                          std::unique_ptr<HttpFilter> filter) {
    for (auto& n : nodes_) {
        if (n.desc.name == name) {
            n.desc = std::move(desc);
            n.filter = std::move(filter);
            sort_nodes();
            return true;
        }
    }
    return false;
}

void FilterChain::sort_nodes() {
    std::stable_sort(nodes_.begin(), nodes_.end(), [](const Node& a, const Node& b) {
        return a.desc.priority < b.desc.priority;
    });
}

HttpResponse FilterChain::execute(HttpRequest req, const BackendFn& backend) {
    HttpResponse resp;
    std::map<std::string, std::string> meta;
    std::vector<Node*> entered;
    bool short_circuited = false;

    for (auto& n : nodes_) {
        if (!n.enabled || !n.filter) continue;
        try {
            FilterContext ctx(req, resp, meta, n.desc.capabilities, n.desc.fuel_budget);
            const FilterStatus st = n.filter->on_request(ctx);
            if (st == FilterStatus::StopIteration) {
                short_circuited = true;
                break;
            }
            entered.push_back(&n);
        } catch (const PluginTrap&) {
            ++trap_count_;
            ++fault_count_;
            if (n.desc.fail_closed) {
                return HttpResponse{500, {}, "plugin_trap:" + n.desc.name};
            }
        } catch (...) {
            ++fault_count_;
            if (n.desc.fail_closed) {
                return HttpResponse{500, {}, "plugin_error:" + n.desc.name};
            }
        }
    }

    if (!short_circuited && backend) {
        resp = backend(req);
    }

    // 严格逆序展开已进入的过滤器（不包含触发短路的过滤器）。
    for (auto it = entered.rbegin(); it != entered.rend(); ++it) {
        Node* n = *it;
        try {
            FilterContext ctx(req, resp, meta, n->desc.capabilities, n->desc.fuel_budget);
            (void)n->filter->on_response(ctx);
        } catch (const PluginTrap&) {
            ++trap_count_;
            ++fault_count_;
            if (n->desc.fail_closed) {
                return HttpResponse{500, {}, "plugin_resp_trap:" + n->desc.name};
            }
        } catch (...) {
            ++fault_count_;
            if (n->desc.fail_closed) {
                return HttpResponse{500, {}, "plugin_resp_error:" + n->desc.name};
            }
        }
    }

    return resp;
}

std::uint64_t FilterChain::fault_count() const { return fault_count_; }
std::uint64_t FilterChain::trap_count() const { return trap_count_; }
std::size_t FilterChain::size() const { return nodes_.size(); }

}  // namespace archdesign
