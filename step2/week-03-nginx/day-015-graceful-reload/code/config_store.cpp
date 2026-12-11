#include "config_store.hpp"

#include <cctype>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace {

std::string trim(const std::string& input)
{
    std::size_t begin = 0;
    while (begin < input.size() && std::isspace(static_cast<unsigned char>(input[begin]))) {
        ++begin;
    }
    std::size_t end = input.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(input[end - 1]))) {
        --end;
    }
    return input.substr(begin, end - begin);
}

bool parsePositiveInt(const std::string& value, int& out)
{
    if (value.empty()) {
        return false;
    }
    try {
        std::size_t pos = 0;
        const int parsed = std::stoi(value, &pos, 10);
        if (pos != value.size()) {
            return false;
        }
        out = parsed;
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

} // namespace

ConfigLoadResult ConfigStore::loadAndValidate(const std::string& path)
{
    ConfigLoadResult result;
    std::ifstream in(path);
    if (!in.is_open()) {
        result.error = "cannot open config file: " + path;
        return result;
    }

    WorkerConfig cfg;
    bool has_version = false;
    bool has_workers = false;
    bool has_timeout = false;

    std::string raw_line;
    int line_no = 0;
    while (std::getline(in, raw_line)) {
        ++line_no;
        const std::string line = trim(raw_line);
        if (line.empty() || line[0] == '#') {
            continue;
        }

        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) {
            std::ostringstream oss;
            oss << "syntax error at line " << line_no << ": missing '='";
            result.error = oss.str();
            return result;
        }

        const std::string key = trim(line.substr(0, eq));
        const std::string val = trim(line.substr(eq + 1));

        if (key == "config_version") {
            if (val.empty() || val.find_first_of(" \t\r\n") != std::string::npos) {
                result.error = "config_version must be a non-empty token without whitespace";
                return result;
            }
            cfg.version = val;
            has_version = true;
        } else if (key == "worker_processes") {
            int parsed = 0;
            if (!parsePositiveInt(val, parsed) || parsed < 1 || parsed > 16) {
                result.error = "worker_processes must be an integer in [1, 16]";
                return result;
            }
            cfg.worker_processes = parsed;
            has_workers = true;
        } else if (key == "worker_shutdown_timeout_ms") {
            int parsed = 0;
            if (!parsePositiveInt(val, parsed) || parsed < 50 || parsed > 60000) {
                result.error = "worker_shutdown_timeout_ms must be an integer in [50, 60000]";
                return result;
            }
            cfg.worker_shutdown_timeout_ms = parsed;
            has_timeout = true;
        } else {
            result.error = "unknown directive: " + key;
            return result;
        }
    }

    if (!has_version || !has_workers || !has_timeout) {
        result.error = "missing required directive (config_version, worker_processes, or worker_shutdown_timeout_ms)";
        return result;
    }

    result.ok = true;
    result.config = cfg;
    return result;
}
