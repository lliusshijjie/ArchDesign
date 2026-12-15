#include "filter_scenarios.hpp"
#include "builtin_filters.hpp"

#include <iostream>
#include <string>

namespace {

int countOccurrences(const std::string& hay, const std::string& needle)
{
    int count = 0;
    std::size_t pos = 0;
    while (true) {
        const std::size_t found = hay.find(needle, pos);
        if (found == std::string::npos) {
            break;
        }
        ++count;
        pos = found + needle.size();
    }
    return count;
}

} // namespace

int runOrderHeaderAndChunkedScenario()
{
    std::cout << "=== Scenario 1: order_header_and_chunked ===\n";

    // Order A (NGINX default top-insertion): SubReplace runs BEFORE Chunked -> Terminal.
    FilterChain order_a;
    auto term_a = makeTerminalWriteModule(1);
    auto chunked_a = makeChunkedFilterModule(false);
    auto sub_a = makeSubReplaceFilterModule("HOST", "cdn.example.com", true);
    order_a.pushFront(term_a.name, term_a.header_fn, term_a.body_fn);
    order_a.pushFront(chunked_a.name, chunked_a.header_fn, chunked_a.body_fn);
    order_a.pushFront(sub_a.name, sub_a.header_fn, sub_a.body_fn);

    FilterRequest req_a;
    req_a.content_length_n = 16; // initial length of "hello HOST world"
    order_a.sendHeader(req_a);
    order_a.outputBody(req_a, {{"hello HOST world", false, true}});

    std::string hdr_a;
    std::string body_a;
    std::string decoded_a;
    const bool split_a = splitHttpWire(req_a.wire_output, hdr_a, body_a);
    const bool decode_a = decodeChunkedWire(body_a, decoded_a);

    std::cout << "[Order A: Sub -> Chunked] cl=" << req_a.content_length_n
              << " chunked=" << req_a.chunked
              << " te=" << req_a.getHeader("Transfer-Encoding")
              << " wire_decode_ok=" << decode_a
              << " body=\"" << decoded_a << "\"\n";

    if (!split_a || !decode_a || req_a.content_length_n != -1 || !req_a.chunked ||
        req_a.getHeader("Transfer-Encoding") != "chunked" ||
        decoded_a != "hello cdn.example.com world") {
        std::cerr << "FAIL: Order A failed valid chunked framing\n";
        return 1;
    }

    // Order B1 (broken header order): Chunked runs BEFORE SubReplace clears Content-Length.
    FilterChain order_b1;
    auto term_b1 = makeTerminalWriteModule(1);
    auto sub_b1 = makeSubReplaceFilterModule("HOST", "cdn.example.com", true);
    auto chunked_b1 = makeChunkedFilterModule(false);
    order_b1.pushFront(term_b1.name, term_b1.header_fn, term_b1.body_fn);
    order_b1.pushFront(sub_b1.name, sub_b1.header_fn, sub_b1.body_fn);
    order_b1.pushFront(chunked_b1.name, chunked_b1.header_fn, chunked_b1.body_fn);

    FilterRequest req_b1;
    req_b1.content_length_n = 16;
    order_b1.sendHeader(req_b1);
    order_b1.outputBody(req_b1, {{"hello HOST world", false, true}});

    std::cout << "[Order B1: Chunked -> Sub] cl=" << req_b1.content_length_n
              << " chunked=" << req_b1.chunked
              << " te=\"" << req_b1.getHeader("Transfer-Encoding")
              << "\" has_cl_on_wire=" << (req_b1.wire_output.find("Content-Length") != std::string::npos) << "\n";
    if (req_b1.chunked || !req_b1.getHeader("Transfer-Encoding").empty() ||
        req_b1.wire_output.find("Content-Length") != std::string::npos) {
        std::cerr << "FAIL: Order B1 unexpectedly framed response despite wrong header order\n";
        return 1;
    }

    // Order B2 (broken body order): Chunked forced BEFORE SubReplace -> mutating body breaks hex length.
    FilterChain order_b2;
    auto term_b2 = makeTerminalWriteModule(1);
    auto sub_b2 = makeSubReplaceFilterModule("HOST", "cdn.example.com", true);
    auto chunked_b2 = makeChunkedFilterModule(true);
    order_b2.pushFront(term_b2.name, term_b2.header_fn, term_b2.body_fn);
    order_b2.pushFront(sub_b2.name, sub_b2.header_fn, sub_b2.body_fn);
    order_b2.pushFront(chunked_b2.name, chunked_b2.header_fn, chunked_b2.body_fn);

    FilterRequest req_b2;
    req_b2.content_length_n = 16;
    order_b2.sendHeader(req_b2);
    order_b2.outputBody(req_b2, {{"hello HOST world", false, true}});

    std::string hdr_b2;
    std::string body_b2;
    std::string decoded_b2;
    splitHttpWire(req_b2.wire_output, hdr_b2, body_b2);
    const bool decode_b2 = decodeChunkedWire(body_b2, decoded_b2);

    std::cout << "[Order B2: Forced Chunked -> Sub] chunked=" << req_b2.chunked
              << " wire_decode_ok=" << decode_b2 << "\n";
    if (decode_b2) {
        std::cerr << "FAIL: mutating body after Chunked should corrupt chunk frame\n";
        return 1;
    }

    std::cout << "PASS: Scenario 1 verified filter order dictates header negotiation and valid chunk framing.\n";
    return 0;
}

int runOrderTransformVsCompressScenario()
{
    std::cout << "=== Scenario 2: order_transform_vs_compress ===\n";
    const std::string origin = "AAAAAHOSTBBBBB";

    // Order A: SubReplace -> RleCompress -> Chunked -> Terminal
    FilterChain order_a;
    order_a.appendBack("sub_replace",
                       makeSubReplaceFilterModule("HOST", "cdn.example.com", true).header_fn,
                       makeSubReplaceFilterModule("HOST", "cdn.example.com", true).body_fn);
    order_a.appendBack("rle_compress",
                       makeRleCompressFilterModule().header_fn,
                       makeRleCompressFilterModule().body_fn);
    order_a.appendBack("chunked",
                       makeChunkedFilterModule(false).header_fn,
                       makeChunkedFilterModule(false).body_fn);
    order_a.appendBack("terminal",
                       makeTerminalWriteModule(1).header_fn,
                       makeTerminalWriteModule(1).body_fn);

    FilterRequest req_a;
    req_a.content_length_n = static_cast<long long>(origin.size());
    order_a.sendHeader(req_a);
    order_a.outputBody(req_a, {{origin, false, true}});

    std::string hdr_a, wire_body_a, unchunked_a, plain_a;
    const bool ok_a = splitHttpWire(req_a.wire_output, hdr_a, wire_body_a) &&
                      decodeChunkedWire(wire_body_a, unchunked_a) &&
                      rleDecompressBytes(unchunked_a, plain_a);

    std::cout << "[Order A: Sub -> Compress -> Chunked] ce=" << req_a.getHeader("Content-Encoding")
              << " te=" << req_a.getHeader("Transfer-Encoding")
              << " decode_ok=" << ok_a << " plain=\"" << plain_a << "\"\n";
    if (!ok_a || plain_a != "AAAAAcdn.example.comBBBBB") {
        std::cerr << "FAIL: Order A did not preserve transformed text across compress + chunked\n";
        return 1;
    }

    // Order B: RleCompress -> SubReplace -> Chunked -> Terminal (SubReplace tries to match ciphertext!)
    FilterChain order_b;
    order_b.appendBack("rle_compress",
                       makeRleCompressFilterModule().header_fn,
                       makeRleCompressFilterModule().body_fn);
    order_b.appendBack("sub_replace",
                       makeSubReplaceFilterModule("HOST", "cdn.example.com", true).header_fn,
                       makeSubReplaceFilterModule("HOST", "cdn.example.com", true).body_fn);
    order_b.appendBack("chunked",
                       makeChunkedFilterModule(false).header_fn,
                       makeChunkedFilterModule(false).body_fn);
    order_b.appendBack("terminal",
                       makeTerminalWriteModule(1).header_fn,
                       makeTerminalWriteModule(1).body_fn);

    FilterRequest req_b;
    req_b.content_length_n = static_cast<long long>(origin.size());
    order_b.sendHeader(req_b);
    order_b.outputBody(req_b, {{origin, false, true}});

    std::string hdr_b, wire_body_b, unchunked_b, plain_b;
    const bool ok_b = splitHttpWire(req_b.wire_output, hdr_b, wire_body_b) &&
                      decodeChunkedWire(wire_body_b, unchunked_b) &&
                      rleDecompressBytes(unchunked_b, plain_b);

    std::cout << "[Order B: Compress -> Sub -> Chunked] decode_ok=" << ok_b
              << " plain=\"" << plain_b << "\"\n";
    if (!ok_b || plain_b == "AAAAAcdn.example.comBBBBB") {
        std::cerr << "FAIL: SubReplace should not succeed after compression mutated plaintext\n";
        return 1;
    }

    std::cout << "PASS: Scenario 2 verified SubReplace must run BEFORE Compression filter.\n";
    return 0;
}

int runFlushLastBufAndPostponeScenario()
{
    std::cout << "=== Scenario 3: flush_lastbuf_and_postpone ===\n";

    // Part A: postpone_output=24 coalesces 5 framed 9-byte chunks into 2 write_calls.
    FilterChain chain_a;
    chain_a.appendBack("chunked",
                       makeChunkedFilterModule(false).header_fn,
                       makeChunkedFilterModule(false).body_fn);
    chain_a.appendBack("terminal",
                       makeTerminalWriteModule(24).header_fn,
                       makeTerminalWriteModule(24).body_fn);

    FilterRequest req_a;
    req_a.content_length_n = -1;
    chain_a.sendHeader(req_a);
    chain_a.outputBody(req_a, {{"aaaa", false, false}});
    chain_a.outputBody(req_a, {{"bbbb", false, false}});
    chain_a.outputBody(req_a, {{"cccc", false, false}});
    chain_a.outputBody(req_a, {{"dddd", false, false}});
    chain_a.outputBody(req_a, {{"eeee", false, true}});

    std::string hdr_a, body_a, decoded_a;
    const bool ok_a = splitHttpWire(req_a.wire_output, hdr_a, body_a) &&
                      decodeChunkedWire(body_a, decoded_a);
    const int term_count_a = countOccurrences(body_a, "0\r\n\r\n");

    std::cout << "[postpone_output=24] write_calls=" << req_a.write_calls
              << " terminators=" << term_count_a
              << " decoded=\"" << decoded_a << "\"\n";
    if (!ok_a || req_a.write_calls != 2 || term_count_a != 1 || decoded_a != "aaaabbbbccccddddeeee") {
        std::cerr << "FAIL: postpone_output coalescing or single last_buf terminator failed\n";
        return 1;
    }

    // Part B: flush=true forces immediate flush WITHOUT emitting 0\r\n\r\n before last_buf.
    FilterRequest req_b;
    req_b.content_length_n = -1;
    chain_a.sendHeader(req_b);
    chain_a.outputBody(req_b, {{"p1", true, false}});
    const int writes_after_flush = req_b.write_calls;
    const int term_after_flush = countOccurrences(req_b.wire_output, "0\r\n\r\n");
    chain_a.outputBody(req_b, {{"p2", false, true}});
    const int term_at_end = countOccurrences(req_b.wire_output, "0\r\n\r\n");

    std::string hdr_b, body_b, decoded_b;
    const bool ok_b = splitHttpWire(req_b.wire_output, hdr_b, body_b) &&
                      decodeChunkedWire(body_b, decoded_b);

    std::cout << "[flush vs last_buf] writes_after_flush=" << writes_after_flush
              << " term_after_flush=" << term_after_flush
              << " term_at_end=" << term_at_end
              << " decoded=\"" << decoded_b << "\"\n";
    if (!ok_b || writes_after_flush != 1 || term_after_flush != 0 || term_at_end != 1 ||
        decoded_b != "p1p2") {
        std::cerr << "FAIL: flush=true vs last_buf=true semantics violated\n";
        return 1;
    }

    // Part C: forgetting clearContentLength() in SubReplace emits mismatched Content-Length.
    FilterChain chain_c;
    auto broken_sub = makeSubReplaceFilterModule("X", "LONG_TOKEN", false);
    auto chunked_c = makeChunkedFilterModule(false);
    auto term_c = makeTerminalWriteModule(1);
    chain_c.appendBack(broken_sub.name, broken_sub.header_fn, broken_sub.body_fn);
    chain_c.appendBack(chunked_c.name, chunked_c.header_fn, chunked_c.body_fn);
    chain_c.appendBack(term_c.name, term_c.header_fn, term_c.body_fn);

    FilterRequest req_c;
    req_c.content_length_n = 3; // "aXb"
    chain_c.sendHeader(req_c);
    chain_c.outputBody(req_c, {{"aXb", false, true}});

    std::string hdr_c, body_c;
    splitHttpWire(req_c.wire_output, hdr_c, body_c);
    std::cout << "[missing clear_cl] header_cl=" << req_c.content_length_n
              << " actual_body_bytes=" << body_c.size() << "\n";
    if (req_c.content_length_n == static_cast<long long>(body_c.size())) {
        std::cerr << "FAIL: expected Content-Length mismatch when clearContentLength omitted\n";
        return 1;
    }

    std::cout << "PASS: Scenario 3 verified postpone coalescing, flush vs last_buf, and clearContentLength guard.\n";
    return 0;
}

int runAllScenarios()
{
    if (runOrderHeaderAndChunkedScenario() != 0) {
        return 1;
    }
    if (runOrderTransformVsCompressScenario() != 0) {
        return 1;
    }
    if (runFlushLastBufAndPostponeScenario() != 0) {
        return 1;
    }
    return 0;
}
