#include "builtin_filters.hpp"

#include <algorithm>
#include <cstdint>
#include <sstream>

namespace {

std::string toHexLower(std::size_t val)
{
    std::ostringstream oss;
    oss << std::hex << val;
    return oss.str();
}

std::string replaceAllText(const std::string& input,
                           const std::string& from,
                           const std::string& to)
{
    if (from.empty()) {
        return input;
    }
    std::string out;
    std::size_t pos = 0;
    while (true) {
        const std::size_t found = input.find(from, pos);
        if (found == std::string::npos) {
            out.append(input, pos, input.size() - pos);
            break;
        }
        out.append(input, pos, found - pos);
        out.append(to);
        pos = found + from.size();
    }
    return out;
}

} // namespace

FilterChain::ModuleEntry makeTerminalWriteModule(std::size_t postpone_output)
{
    auto hdr = [](FilterRequest& req, FilterChain::NextHeaderFn next) {
        std::ostringstream oss;
        oss << "HTTP/1.1 " << req.status_code << " " << req.status_reason << "\r\n";
        if (req.content_length_n >= 0) {
            oss << "Content-Length: " << req.content_length_n << "\r\n";
        }
        for (const auto& kv : req.headers) {
            oss << kv.first << ": " << kv.second << "\r\n";
        }
        oss << "\r\n";
        req.wire_output.append(oss.str());
        req.header_sent = true;
        return next(req);
    };

    auto body = [postpone_output](FilterRequest& req,
                                  std::vector<BufChunk> chunks,
                                  FilterChain::NextBodyFn next) {
        bool saw_flush_or_last = false;
        for (const auto& ch : chunks) {
            req.pending_write_buf.append(ch.data);
            if (ch.flush || ch.last_buf) {
                saw_flush_or_last = true;
            }
        }
        if (saw_flush_or_last || req.pending_write_buf.size() >= postpone_output) {
            if (!req.pending_write_buf.empty()) {
                req.wire_output.append(req.pending_write_buf);
                req.pending_write_buf.clear();
                ++req.write_calls;
            }
        }
        return next(req, std::move(chunks));
    };

    return {"header_and_write", hdr, body};
}

FilterChain::ModuleEntry makeChunkedFilterModule(bool force_chunked)
{
    auto hdr = [force_chunked](FilterRequest& req, FilterChain::NextHeaderFn next) {
        if (req.content_length_n < 0 || force_chunked) {
            req.chunked = true;
            req.setHeader("Transfer-Encoding", "chunked");
            if (force_chunked) {
                req.clearContentLength();
            }
        }
        return next(req);
    };

    auto body = [](FilterRequest& req,
                   std::vector<BufChunk> chunks,
                   FilterChain::NextBodyFn next) {
        if (!req.chunked) {
            return next(req, std::move(chunks));
        }
        std::vector<BufChunk> framed;
        framed.reserve(chunks.size() + 1);
        for (const auto& ch : chunks) {
            if (!ch.data.empty()) {
                BufChunk out;
                out.data = toHexLower(ch.data.size()) + "\r\n" + ch.data + "\r\n";
                out.flush = ch.flush;
                out.last_buf = false;
                framed.push_back(std::move(out));
            }
            if (ch.last_buf) {
                BufChunk end_mark;
                end_mark.data = "0\r\n\r\n";
                end_mark.flush = true;
                end_mark.last_buf = true;
                framed.push_back(std::move(end_mark));
            }
        }
        return next(req, std::move(framed));
    };

    return {"chunked", hdr, body};
}

FilterChain::ModuleEntry makeSubReplaceFilterModule(std::string from,
                                                    std::string to,
                                                    bool clear_content_length)
{
    auto hdr = [clear_content_length](FilterRequest& req, FilterChain::NextHeaderFn next) {
        if (clear_content_length) {
            req.clearContentLength();
        }
        return next(req);
    };

    auto body = [from = std::move(from), to = std::move(to)](FilterRequest& req,
                                                              std::vector<BufChunk> chunks,
                                                              FilterChain::NextBodyFn next) {
        for (auto& ch : chunks) {
            ch.data = replaceAllText(ch.data, from, to);
        }
        return next(req, std::move(chunks));
    };

    return {"sub_replace", hdr, body};
}

FilterChain::ModuleEntry makeRleCompressFilterModule()
{
    auto hdr = [](FilterRequest& req, FilterChain::NextHeaderFn next) {
        req.clearContentLength();
        req.setHeader("Content-Encoding", "x-rle");
        return next(req);
    };

    auto body = [](FilterRequest& req,
                   std::vector<BufChunk> chunks,
                   FilterChain::NextBodyFn next) {
        for (auto& ch : chunks) {
            if (!ch.data.empty()) {
                ch.data = rleCompressBytes(ch.data);
            }
        }
        return next(req, std::move(chunks));
    };

    return {"rle_compress", hdr, body};
}

bool splitHttpWire(const std::string& wire, std::string& header_out, std::string& body_out)
{
    const std::size_t sep = wire.find("\r\n\r\n");
    if (sep == std::string::npos) {
        return false;
    }
    header_out = wire.substr(0, sep + 4);
    body_out = wire.substr(sep + 4);
    return true;
}

bool decodeChunkedWire(const std::string& chunked_body, std::string& decoded_out)
{
    decoded_out.clear();
    std::size_t pos = 0;
    while (pos < chunked_body.size()) {
        const std::size_t line_end = chunked_body.find("\r\n", pos);
        if (line_end == std::string::npos) {
            return false;
        }
        const std::string hex_len = chunked_body.substr(pos, line_end - pos);
        if (hex_len.empty()) {
            return false;
        }
        std::size_t chunk_len = 0;
        try {
            std::size_t parsed = 0;
            chunk_len = std::stoul(hex_len, &parsed, 16);
            if (parsed != hex_len.size()) {
                return false;
            }
        } catch (...) {
            return false;
        }

        pos = line_end + 2;
        if (chunk_len == 0) {
            return pos + 2 <= chunked_body.size() &&
                   chunked_body.compare(pos, 2, "\r\n") == 0 &&
                   (pos + 2 == chunked_body.size());
        }
        if (pos + chunk_len + 2 > chunked_body.size()) {
            return false;
        }
        decoded_out.append(chunked_body, pos, chunk_len);
        pos += chunk_len;
        if (chunked_body.compare(pos, 2, "\r\n") != 0) {
            return false;
        }
        pos += 2;
    }
    return false;
}

std::string rleCompressBytes(const std::string& input)
{
    std::string out = "RLE1:";
    std::size_t i = 0;
    while (i < input.size()) {
        const char ch = input[i];
        std::size_t run = 1;
        while (i + run < input.size() && input[i + run] == ch && run < 255) {
            ++run;
        }
        out.push_back(static_cast<char>(static_cast<std::uint8_t>(run)));
        out.push_back(ch);
        i += run;
    }
    return out;
}

bool rleDecompressBytes(const std::string& compressed, std::string& plain_out)
{
    plain_out.clear();
    const std::string prefix = "RLE1:";
    if (compressed.rfind(prefix, 0) != 0) {
        return false;
    }
    std::size_t pos = prefix.size();
    if ((compressed.size() - pos) % 2 != 0) {
        return false;
    }
    while (pos < compressed.size()) {
        const std::uint8_t count = static_cast<std::uint8_t>(compressed[pos]);
        const char ch = compressed[pos + 1];
        if (count == 0) {
            return false;
        }
        plain_out.append(count, ch);
        pos += 2;
    }
    return true;
}
