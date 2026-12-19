#include "dynamic_proxy.hpp"

void DynamicProxy::activateBundle(const LabXdsBundle& bundle)
{
    active_routes_ = bundle.routes;
    active_cluster_to_eds_.clear();
    for (const auto& c : bundle.clusters) {
        active_cluster_to_eds_.insert_or_assign(c.name, c.eds_name);
    }
}

LabAck DynamicProxy::pushXdsBundle(const LabXdsBundle& bundle)
{
    const LabAck ack = xds_.onXdsBundle(bundle, pool_.readyEdsNames());
    if (!ack.is_nack && !ack.stale_ignored && !ack.warming) {
        activateBundle(bundle);
    }
    return ack;
}

bool DynamicProxy::pushEdsUpdate(const LabEdsUpdate& update)
{
    pool_.applyEds(update);
    LabXdsBundle promoted;
    if (xds_.tryPromoteWarming(pool_.readyEdsNames(), promoted)) {
        activateBundle(promoted);
        return true;
    }
    return false;
}

void DynamicProxy::setMemoryPressure(double pressure)
{
    overload_.setPressure(pressure);
}

LabProxyDecision DynamicProxy::handleRequest(const std::string& path, bool client_wants_keepalive)
{
    LabProxyDecision dec;
    dec.active_version = xds_.activeVersion();
    dec.keep_alive = client_wants_keepalive;

    if (path == "/healthz") {
        dec.http_status = 200;
        dec.detail = "health_bypass";
        return dec;
    }

    if (overload_.stopAccepting()) {
        overload_.recordRejected503();
        dec.http_status = 503;
        dec.keep_alive = false;
        dec.detail = "overload_stop_accepting";
        return dec;
    }
    if (overload_.disableKeepalive()) {
        dec.keep_alive = false;
    }

    const LabRoute* matched = nullptr;
    for (const auto& r : active_routes_) {
        if (path.rfind(r.prefix, 0) == 0) {
            if (matched == nullptr || r.prefix.size() > matched->prefix.size()) {
                matched = &r;
            }
        }
    }
    if (matched == nullptr) {
        dec.http_status = 404;
        dec.detail = "route_not_found";
        return dec;
    }
    dec.cluster_name = matched->cluster_name;

    auto cit = active_cluster_to_eds_.find(matched->cluster_name);
    if (cit == active_cluster_to_eds_.end()) {
        dec.http_status = 503;
        dec.detail = "cluster_not_found";
        return dec;
    }
    const std::string& eds_name = cit->second;
    const std::string ep_id = pool_.pickEndpoint(eds_name, outlier_.ejectedSet(), false);
    if (ep_id.empty()) {
        dec.http_status = 503;
        dec.detail = "no_healthy_upstream";
        return dec;
    }

    dec.request_id = next_req_id_++;
    dec.endpoint_id = ep_id;
    dec.http_status = 200;
    dec.detail = overload_.disableKeepalive() ? "ok_no_keepalive" : "ok";
    pool_.beginRequest(eds_name, ep_id);
    request_eds_map_.insert_or_assign(dec.request_id, eds_name);
    return dec;
}

void DynamicProxy::finishRequest(const LabProxyDecision& dec,
                                 int upstream_http_status,
                                 int64_t now_ms)
{
    if (dec.request_id == 0) {
        return;
    }
    auto it = request_eds_map_.find(dec.request_id);
    if (it == request_eds_map_.end()) {
        return;
    }
    const std::string eds_name = std::move(it->second);
    request_eds_map_.erase(it);

    pool_.endRequest(eds_name, dec.endpoint_id);
    outlier_.recordResult(dec.endpoint_id,
                          upstream_http_status,
                          now_ms,
                          pool_.allEndpointIds(eds_name));
}

size_t DynamicProxy::tick(int64_t now_ms)
{
    return outlier_.recoverExpired(now_ms);
}

bool DynamicProxy::isEndpointDraining(const std::string& eds_name, const std::string& ep_id) const
{
    return pool_.isDraining(eds_name, ep_id);
}

bool DynamicProxy::hasEndpoint(const std::string& eds_name, const std::string& ep_id) const
{
    return pool_.hasEndpoint(eds_name, ep_id);
}

bool DynamicProxy::isEndpointEjected(const std::string& ep_id) const
{
    return outlier_.isEjected(ep_id);
}
