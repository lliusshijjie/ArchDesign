// tests_config.cpp
//
// Day 50 配置中心 14 项单元测试。

#include <string>
#include <vector>

#include "tests/test_support.hpp"

namespace archdesign::test {

void test_publish_and_namespace_isolation() {
    ConfigServer server;
    auto p1 = server.publish("prod/pay", {{"timeout_ms", "200"}}, 10);
    auto s1 = server.publish("staging/pay", {{"timeout_ms", "800"}}, 11);

    check(p1.version == 1 && s1.version == 1, "versions are independent per namespace");

    ClientIdentity cli{"node-1", {}};
    auto pr = server.pull("prod/pay", cli, 12);
    auto sr = server.pull("staging/pay", cli, 12);
    auto ur = server.pull("unknown/ns", cli, 12);

    check(pr.status == PollStatus::Changed && pr.snapshot->values.at("timeout_ms") == "200",
          "prod pull returns prod value");
    check(sr.status == PollStatus::Changed && sr.snapshot->values.at("timeout_ms") == "800",
          "staging pull returns staging value");
    check(ur.status == PollStatus::NotModified && !ur.snapshot.has_value(),
          "unknown namespace returns not modified");
}

void test_rollback_bumps_version_monotonically() {
    ConfigServer server;
    auto v1 = server.publish("app", {{"mode", "safe"}}, 10);
    auto v2 = server.publish("app", {{"mode", "fast"}}, 20);
    auto v3 = server.rollback("app", v1.version, 30);

    check(v1.version == 1 && v2.version == 2 && v3.version == 3,
          "rollback creates strictly newer version");
    check(v3.values.at("mode") == "safe", "rollback restores target values");

    ConfigClient client("app", {"c1", {}});
    check(client.apply_push(v2), "client accepts v2");
    check(client.apply_push(v3), "client accepts rollback v3 because version is monotonic");
    check(client.get("mode") == "safe", "client rolled back to safe");
    check(server.history("app").size() == 3, "history keeps all immutable releases");
}

void test_long_poll_immediate_when_behind() {
    ConfigServer server;
    server.publish("app", {{"k", "v1"}}, 100);
    PollResult got;
    auto st = server.long_poll("app", {"c1", {}}, 0, 5000, 110,
                               [&](const PollResult& r) { got = r; });

    check(st == PollStatus::Changed, "immediate return when behind");
    check(got.status == PollStatus::Changed && got.snapshot->version == 1,
          "callback received latest snapshot");
    check(server.pending_waiters() == 0, "no waiter queued");
}

void test_long_poll_wakes_on_publish() {
    ConfigServer server;
    server.publish("app", {{"k", "v1"}}, 100);
    bool called = false;
    PollResult got;
    auto st = server.long_poll("app", {"c1", {}}, 1, 5000, 110, [&](const PollResult& r) {
        called = true;
        got = r;
    });
    check(st == PollStatus::Pending && !called, "waiter parked");
    check(server.pending_waiters() == 1, "one pending waiter");

    server.publish("other", {{"x", "1"}}, 120);
    check(!called && server.pending_waiters() == 1, "other namespace does not wake waiter");

    server.publish("app", {{"k", "v2"}}, 130);
    check(called && got.status == PollStatus::Changed && got.snapshot->values.at("k") == "v2",
          "publish wakes matching waiter");
    check(server.pending_waiters() == 0, "waiter removed after wake");
}

void test_long_poll_timeout_304() {
    ConfigServer server;
    server.publish("app", {{"k", "v1"}}, 100);
    PollResult got;
    bool called = false;
    auto st = server.long_poll("app", {"c1", {}}, 1, 1000, 100, [&](const PollResult& r) {
        called = true;
        got = r;
    });
    check(st == PollStatus::Pending, "long poll parked");

    check(server.advance_time(1099) == 0 && !called, "not expired yet");
    check(server.advance_time(1100) == 1 && called, "expired at deadline");
    check(got.status == PollStatus::NotModified && !got.snapshot.has_value(),
          "timeout returns 304 NotModified");
}

void test_canary_by_instance_allowlist() {
    ConfigServer server;
    server.publish("app", {{"ratio", "0"}}, 10);
    CanaryRule rule;
    rule.allow_instances.insert("canary-1");
    server.publish_canary("app", {{"ratio", "100"}}, rule, 20);

    auto hit = server.pull("app", {"canary-1", {}}, 25);
    auto miss = server.pull("app", {"prod-2", {}}, 25);

    check(hit.snapshot->is_canary && hit.snapshot->values.at("ratio") == "100",
          "allowlisted instance gets canary");
    check(!miss.snapshot->is_canary && miss.snapshot->values.at("ratio") == "0",
          "other instance stays on baseline");
}

void test_canary_by_label_and_percentage() {
    ConfigServer server;
    server.publish("app", {{"color", "blue"}}, 10);

    CanaryRule label_rule;
    label_rule.match_labels = {{"region", "cn-sh"}, {"tier", "beta"}};
    server.publish_canary("app", {{"color", "green"}}, label_rule, 20);

    auto matched = server.pull("app", {"n1", {{"region", "cn-sh"}, {"tier", "beta"}}}, 25);
    auto partial = server.pull("app", {"n2", {{"region", "cn-sh"}, {"tier", "prod"}}}, 25);
    check(matched.snapshot->is_canary && matched.snapshot->values.at("color") == "green",
          "exact label match hits canary");
    check(!partial.snapshot->is_canary && partial.snapshot->values.at("color") == "blue",
          "partial label match misses canary");

    CanaryRule pct_rule;
    pct_rule.percentage = 20;
    server.publish_canary("app", {{"color", "gold"}}, pct_rule, 30);

    int canary_hits = 0;
    for (int i = 0; i < 200; ++i) {
        auto r = server.pull("app", {"inst-" + std::to_string(i), {}}, 35);
        if (r.snapshot->is_canary) ++canary_hits;
    }
    check(canary_hits > 15 && canary_hits < 65,
          "percentage rollout matches roughly 20% deterministically");
    auto r1 = server.pull("app", {"inst-7", {}}, 36);
    auto r2 = server.pull("app", {"inst-7", {}}, 37);
    check(r1.snapshot->is_canary == r2.snapshot->is_canary,
          "percentage rollout is sticky per instance");
}

void test_canary_promote_and_abort() {
    ConfigServer server;
    server.publish("app", {{"flag", "off"}}, 10);
    CanaryRule rule;
    rule.allow_instances.insert("c1");
    auto canary = server.publish_canary("app", {{"flag", "on"}}, rule, 20);
    check(canary.is_canary && canary.version == 2, "canary version 2");

    auto promoted = server.promote_canary("app", 30);
    check(!promoted.is_canary && promoted.version == 3 && promoted.values.at("flag") == "on",
          "promote creates new baseline");
    check(server.pull("app", {"regular", {}}, 31).snapshot->values.at("flag") == "on",
          "regular node sees promoted value");

    server.publish_canary("app", {{"flag", "bad"}}, rule, 40);
    ConfigClient canary_cli("app", {"c1", {}});
    canary_cli.sync_from_server(server, 41);
    check(canary_cli.get("flag") == "bad", "canary client received bad canary");

    auto aborted = server.abort_canary("app", 50);
    check(!aborted.is_canary && aborted.values.at("flag") == "on" && aborted.version == 5,
          "abort restores baseline with newer version");
    check(canary_cli.sync_from_server(server, 51), "canary client accepts abort revert");
    check(canary_cli.get("flag") == "on", "canary client reverted to baseline");
}

void test_client_change_listener_diff() {
    ConfigClient client("app", {"c1", {}});
    std::vector<KeyDiff> captured;
    client.on_change([&](const std::vector<KeyDiff>& diffs, const ConfigSnapshot&) {
        captured = diffs;
    });

    client.apply_push({"app", 1, {{"a", "1"}, {"b", "2"}}, false, 10});
    check(captured.size() == 2, "initial apply reports 2 added keys");

    client.apply_push({"app", 2, {{"a", "1"}, {"b", "20"}, {"c", "3"}}, false, 20});
    check(captured.size() == 2, "second apply reports 1 modified and 1 added");
    bool saw_mod = false, saw_add = false;
    for (const auto& d : captured) {
        if (d.key == "b" && d.kind == DiffKind::Modified && d.old_value == "2" &&
            d.new_value == "20") {
            saw_mod = true;
        }
        if (d.key == "c" && d.kind == DiffKind::Added && d.new_value == "3") {
            saw_add = true;
        }
    }
    check(saw_mod && saw_add, "diff contains accurate old/new values");

    client.apply_push({"app", 3, {{"a", "1"}}, false, 30});
    check(captured.size() == 2 && captured[0].kind == DiffKind::Removed &&
              captured[1].kind == DiffKind::Removed,
          "removal diff recorded");
}

void test_client_rejects_invalid_config_keeps_lkg() {
    ConfigClient client("app", {"c1", {}});
    client.set_validator([](const ConfigMap& m, std::string& err) {
        auto it = m.find("max_conn");
        if (it == m.end() || std::stoi(it->second) <= 0) {
            err = "max_conn must be positive";
            return false;
        }
        return true;
    });

    check(client.apply_push({"app", 1, {{"max_conn", "100"}}, false, 10}), "valid v1 accepted");
    check(!client.apply_push({"app", 2, {{"max_conn", "-5"}}, false, 20}), "invalid v2 rejected");
    check(client.current_version() == 1 && client.get("max_conn") == "100",
          "LKG retained after rejection");
    check(client.rejected_count() == 1 && !client.last_error().empty(),
          "rejection counter and error populated");
}

void test_client_outage_retains_memory_cache() {
    ConfigServer server;
    server.publish("app", {{"limit", "50"}}, 10);

    ConfigClient client("app", {"c1", {}});
    check(client.sync_from_server(server, 11), "initial sync succeeds");

    server.set_available(false);
    check(!client.sync_from_server(server, 20), "sync fails gracefully during outage");
    check(client.get("limit") == "50" && client.current_version() == 1,
          "in-memory cache retained during outage");
}

void test_client_bootstrap_from_local_disk_snapshot() {
    ConfigServer server;
    server.publish("app", {{"endpoint", "https://prod.internal"}}, 10);
    DiskSnapshot disk;

    ConfigClient warm("app", {"c1", {}});
    check(warm.bootstrap(server, 11, &disk), "warm bootstrap succeeds and writes disk snapshot");
    check(disk.snapshot.has_value() && disk.snapshot->version == 1, "disk snapshot saved");

    server.set_available(false);
    ConfigClient restarted("app", {"c1", {}});
    check(restarted.bootstrap(server, 50, &disk), "restarted client bootstraps from disk");
    check(restarted.used_disk_fallback(), "fallback flag set");
    check(restarted.get("endpoint") == "https://prod.internal",
          "endpoint recovered from disk snapshot");
}

void test_client_ignores_stale_push() {
    ConfigClient client("app", {"c1", {}});
    check(client.apply_push({"app", 5, {{"v", "five"}}, false, 50}), "v5 applied");
    check(!client.apply_push({"app", 5, {{"v", "dup"}}, false, 55}), "duplicate v5 ignored");
    check(!client.apply_push({"app", 3, {{"v", "three"}}, false, 60}), "older v3 ignored");
    check(client.get("v") == "five" && client.ignored_stale_count() == 2,
          "stale pushes counted and ignored");
}

void test_end_to_end() {
    ConfigServer server;
    DiskSnapshot disk_a;
    server.publish("orders", {{"timeout_ms", "150"}, {"retry", "2"}}, 0);

    ConfigClient node_a("orders", {"node-a", {{"zone", "z1"}}});
    ConfigClient node_b("orders", {"node-b", {{"zone", "z2"}}});
    node_a.set_validator([](const ConfigMap& m, std::string& err) {
        if (std::stoi(m.at("timeout_ms")) < 50) {
            err = "timeout too low";
            return false;
        }
        return true;
    });

    int a_changes = 0;
    node_a.on_change([&](const std::vector<KeyDiff>&, const ConfigSnapshot&) { ++a_changes; });
    check(node_a.bootstrap(server, 1, &disk_a), "node_a bootstrap");
    check(node_b.bootstrap(server, 1), "node_b bootstrap");

    PollResult poll_b;
    server.long_poll("orders", node_b.identity(), node_b.current_version(), 5000, 10,
                     [&](const PollResult& r) { poll_b = r; });

    CanaryRule rule;
    rule.match_labels = {{"zone", "z1"}};
    server.publish_canary("orders", {{"timeout_ms", "300"}}, rule, 20);
    check(node_a.sync_from_server(server, 21, &disk_a), "node_a gets canary");
    check(node_a.get("timeout_ms") == "300" && node_b.get("timeout_ms") == "150",
          "only z1 gets canary");

    server.promote_canary("orders", 30);
    check(poll_b.status == PollStatus::Changed && poll_b.snapshot->values.at("timeout_ms") == "300",
          "node_b woken on promote");
    check(node_b.apply_push(*poll_b.snapshot), "node_b applies promoted config");

    // 推送非法值被 node_a 拒绝后回滚到初始版本 1
    auto bad = server.publish("orders", {{"timeout_ms", "10"}, {"retry", "2"}}, 40);
    check(!node_a.apply_push(bad, &disk_a), "node_a rejects bad timeout");
    check(node_a.get("timeout_ms") == "300", "node_a retains LKG");

    auto rb = server.rollback("orders", 1, 50);
    check(rb.version > bad.version, "rollback version exceeds bad version");
    check(node_a.sync_from_server(server, 51, &disk_a) && node_a.get("timeout_ms") == "150",
          "node_a recovers via monotonic rollback");
    check(a_changes == 3, "node_a saw bootstrap, canary, rollback changes");
}

}  // namespace archdesign::test
