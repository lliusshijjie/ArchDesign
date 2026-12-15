#include "proxy_config.hpp"

#include <cctype>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace {

std::string trim(const std::string& s)
{
    std::size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) {
        ++b;
    }
    std::size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) {
        --e;
    }
    return s.substr(b, e - b);
}

bool parseInt(const std::string& s, int& out)
{
    if (s.empty()) {
        return false;
    }
    try {
        std::size_t pos = 0;
        const int v = std::stoi(s, &pos, 10);
        if (pos != s.size()) {
            return false;
        }
        out = v;
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

bool validToken(const std::string& s)
{
    return !s.empty() && s.find_first_of(" \t\r\n") == std::string::npos;
}

} // namespace

ProxyConfigResult ProxyConfigStore::loadAndValidate(const std::string& path)
{
    ProxyConfigResult res;
    std::ifstream in(path);
    if (!in.is_open()) {
        res.error = "cannot open config file: " + path;
        return res;
    }

    ProxyConfig cfg;
    bool has_version = false;
    bool has_workers = false;
    bool has_timeout = false;
    bool has_port = false;
    bool has_mem = false;
    bool has_temp = false;
    bool has_token = false;
    bool has_tag = false;

    std::string raw;
    int line_no = 0;
    while (std::getline(in, raw)) {
        ++line_no;
        const std::string line = trim(raw);
        if (line.empty() || line[0] == '#') {
            continue;
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) {
            std::ostringstream oss;
            oss << "syntax error on line " << line_no;
            res.error = oss.str();
            return res;
        }
        const std::string k = trim(line.substr(0, eq));
        const std::string v = trim(line.substr(eq + 1));

        if (k == "config_version") {
            if (!validToken(v)) {
                res.error = "invalid config_version";
                return res;
            }
            cfg.version = v;
            has_version = true;
        } else if (k == "worker_processes") {
            int n = 0;
            if (!parseInt(v, n) || n < 1 || n > 8) {
                res.error = "worker_processes must be in [1, 8]";
                return res;
            }
            cfg.worker_processes = n;
            has_workers = true;
        } else if (k == "worker_shutdown_timeout_ms") {
            int n = 0;
            if (!parseInt(v, n) || n < 50 || n > 30000) {
                res.error = "worker_shutdown_timeout_ms must be in [50, 30000]";
                return res;
            }
            cfg.worker_shutdown_timeout_ms = n;
            has_timeout = true;
        } else if (k == "upstream_port") {
            int n = 0;
            if (!parseInt(v, n) || n < 1 || n > 65535) {
                res.error = "upstream_port must be in [1, 65535]";
                return res;
            }
            cfg.upstream_port = n;
            has_port = true;
        } else if (k == "max_mem_bytes") {
            int n = 0;
            if (!parseInt(v, n) || n < 4096 || n > 1048576) {
                res.error = "max_mem_bytes must be in [4096, 1048576]";
                return res;
            }
            cfg.max_mem_bytes = static_cast<std::size_t>(n);
            has_mem = true;
        } else if (k == "max_temp_file_size") {
            int n = 0;
            if (!parseInt(v, n) || n < 0 || n > 16777216) {
                res.error = "max_temp_file_size must be in [0, 16777216]";
                return res;
            }
            cfg.max_temp_file_size = static_cast<std::size_t>(n);
            has_temp = true;
        } else if (k == "required_token") {
            if (!validToken(v)) {
                res.error = "invalid required_token";
                return res;
            }
            cfg.required_token = v;
            has_token = true;
        } else if (k == "filter_tag") {
            if (!validToken(v)) {
                res.error = "invalid filter_tag";
                return res;
            }
            cfg.filter_tag = v;
            has_tag = true;
        } else {
            res.error = "unknown directive: " + k;
            return res;
        }
    }

    if (!has_version || !has_workers || !has_timeout || !has_port ||
        !has_mem || !has_temp || !has_token || !has_tag) {
        res.error = "missing required config directive";
        return res;
    }

    res.ok = true;
    res.config = cfg;
    return res;
}
