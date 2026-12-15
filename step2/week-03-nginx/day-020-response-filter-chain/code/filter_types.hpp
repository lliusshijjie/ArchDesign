#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

struct BufChunk {
    std::string data;
    bool flush = false;
    bool last_buf = false;
};

struct FilterRequest {
    int status_code = 200;
    std::string status_reason = "OK";
    long long content_length_n = -1;
    std::vector<std::pair<std::string, std::string>> headers;

    bool chunked = false;
    bool header_sent = false;
    std::string pending_write_buf;
    std::string wire_output;
    int write_calls = 0;
    std::vector<std::string> filter_trace;

    void clearContentLength()
    {
        content_length_n = -1;
    }

    void setHeader(const std::string& key, const std::string& value)
    {
        for (auto& kv : headers) {
            if (kv.first == key) {
                kv.second = value;
                return;
            }
        }
        headers.emplace_back(key, value);
    }

    std::string getHeader(const std::string& key) const
    {
        for (const auto& kv : headers) {
            if (kv.first == key) {
                return kv.second;
            }
        }
        return "";
    }
};

class FilterChain {
public:
    using NextHeaderFn = std::function<bool(FilterRequest&)>;
    using NextBodyFn = std::function<bool(FilterRequest&, std::vector<BufChunk>)>;

    using HeaderFilterFn = std::function<bool(FilterRequest&, NextHeaderFn)>;
    using BodyFilterFn = std::function<bool(FilterRequest&, std::vector<BufChunk>, NextBodyFn)>;

    struct ModuleEntry {
        std::string name;
        HeaderFilterFn header_fn;
        BodyFilterFn body_fn;
    };

    void pushFront(std::string name, HeaderFilterFn header_fn, BodyFilterFn body_fn)
    {
        entries_.insert(entries_.begin(), {std::move(name), std::move(header_fn), std::move(body_fn)});
    }

    void appendBack(std::string name, HeaderFilterFn header_fn, BodyFilterFn body_fn)
    {
        entries_.push_back({std::move(name), std::move(header_fn), std::move(body_fn)});
    }

    bool sendHeader(FilterRequest& req) const
    {
        return invokeHeader(0, req);
    }

    bool outputBody(FilterRequest& req, std::vector<BufChunk> chunks) const
    {
        return invokeBody(0, req, std::move(chunks));
    }

private:
    bool invokeHeader(std::size_t idx, FilterRequest& req) const
    {
        if (idx >= entries_.size()) {
            return true;
        }
        const auto& e = entries_[idx];
        req.filter_trace.push_back("hdr:" + e.name);
        NextHeaderFn next = [this, idx](FilterRequest& r) {
            return invokeHeader(idx + 1, r);
        };
        if (!e.header_fn) {
            return next(req);
        }
        return e.header_fn(req, next);
    }

    bool invokeBody(std::size_t idx, FilterRequest& req, std::vector<BufChunk> chunks) const
    {
        if (idx >= entries_.size()) {
            return true;
        }
        const auto& e = entries_[idx];
        req.filter_trace.push_back("body:" + e.name);
        NextBodyFn next = [this, idx](FilterRequest& r, std::vector<BufChunk> out) {
            return invokeBody(idx + 1, r, std::move(out));
        };
        if (!e.body_fn) {
            return next(req, std::move(chunks));
        }
        return e.body_fn(req, std::move(chunks), next);
    }

    std::vector<ModuleEntry> entries_;
};
