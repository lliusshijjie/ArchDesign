#include "xds_sync_agent.hpp"

bool XdsSyncAgent::validateBundle(const LabXdsBundle& bundle, std::string& err) const
{
    if (bundle.routes.empty() || bundle.clusters.empty()) {
        err = "routes and clusters must be non-empty";
        return false;
    }
    std::set<std::string> cluster_names;
    for (const auto& c : bundle.clusters) {
        if (c.name.empty() || c.eds_name.empty()) {
            err = "cluster name and eds_name must be non-empty";
            return false;
        }
        if (!cluster_names.insert(c.name).second) {
            err = "duplicate cluster: " + c.name;
            return false;
        }
    }
    std::set<std::string> prefixes;
    for (const auto& r : bundle.routes) {
        if (r.prefix.empty() || r.prefix[0] != '/') {
            err = "invalid route prefix: " + r.prefix;
            return false;
        }
        if (!prefixes.insert(r.prefix).second) {
            err = "duplicate route prefix: " + r.prefix;
            return false;
        }
        if (cluster_names.count(r.cluster_name) == 0) {
            err = "route references unknown cluster: " + r.cluster_name;
            return false;
        }
    }
    return true;
}

LabAck XdsSyncAgent::onXdsBundle(const LabXdsBundle& bundle,
                                 const std::set<std::string>& ready_eds_names)
{
    LabAck ack;
    ack.response_nonce = bundle.nonce;

    if (bundle.sequence > 0 && bundle.sequence <= last_seen_seq_) {
        ack.stale_ignored = true;
        ack.reported_version = active_version_;
        return ack;
    }
    last_seen_seq_ = bundle.sequence;

    std::string err;
    if (!validateBundle(bundle, err)) {
        ++nack_count_;
        ack.is_nack = true;
        ack.reported_version = active_version_;
        ack.error_detail = err;
        return ack;
    }

    bool deps_ready = true;
    for (const auto& c : bundle.clusters) {
        if (ready_eds_names.count(c.eds_name) == 0) {
            deps_ready = false;
            break;
        }
    }

    if (!deps_ready) {
        has_warming_ = true;
        warming_bundle_ = bundle;
        ack.warming = true;
        ack.reported_version = active_version_;  // 尚未激活，继续汇报 LKG 版本
        return ack;
    }

    has_warming_ = false;
    active_version_ = bundle.version_info;
    ++ack_count_;
    ack.reported_version = active_version_;
    return ack;
}

bool XdsSyncAgent::tryPromoteWarming(const std::set<std::string>& ready_eds_names,
                                     LabXdsBundle& out_promoted)
{
    if (!has_warming_) {
        return false;
    }
    for (const auto& c : warming_bundle_.clusters) {
        if (ready_eds_names.count(c.eds_name) == 0) {
            return false;
        }
    }
    out_promoted = warming_bundle_;
    has_warming_ = false;
    active_version_ = out_promoted.version_info;
    ++ack_count_;
    return true;
}
