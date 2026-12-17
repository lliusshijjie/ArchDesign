#include "framing_scenarios.hpp"
#include "grpc_lpm.hpp"
#include "http2_framing.hpp"
#include "proto_wire.hpp"

#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error("Assertion failed: " + msg);
    }
}

void writeAll(int fd, const std::string& bytes)
{
    size_t sent = 0;
    while (sent < bytes.size()) {
        const ssize_t n = ::send(fd, bytes.data() + sent, bytes.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) {
            throw std::runtime_error("socketpair send failed");
        }
        sent += static_cast<size_t>(n);
    }
}

void transferOverSocketPair(const std::string& wire_bytes,
                            size_t writer_slice_bytes,
                            size_t reader_chunk_bytes,
                            Http2ConnectionDemuxer& demuxer)
{
    int sv[2]{-1, -1};
    require(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair must succeed");

    std::exception_ptr writer_err;
    std::thread writer([&]() {
        try {
            size_t off = 0;
            while (off < wire_bytes.size()) {
                const size_t n = std::min(writer_slice_bytes, wire_bytes.size() - off);
                writeAll(sv[1], wire_bytes.substr(off, n));
                off += n;
            }
            ::shutdown(sv[1], SHUT_WR);
        } catch (...) {
            writer_err = std::current_exception();
        }
    });

    std::vector<uint8_t> buf(reader_chunk_bytes);
    std::string transport_err;
    while (true) {
        const ssize_t r = ::recv(sv[0], buf.data(), buf.size(), 0);
        require(r >= 0, "socketpair recv must succeed");
        if (r == 0) {
            break;
        }
        require(demuxer.feedBytes(buf.data(), static_cast<size_t>(r), transport_err),
                "demuxer transport ok: " + transport_err);
    }

    writer.join();
    ::close(sv[0]);
    ::close(sv[1]);
    if (writer_err) {
        std::rethrow_exception(writer_err);
    }
}

void printTraces(const std::vector<FrameTrace>& traces)
{
    for (const auto& t : traces) {
        std::cout << "  [frame#" << t.frame_index
                  << " stream=" << t.stream_id
                  << " wire=" << t.wire_payload_len << "B"
                  << " unpadded=" << t.unpadded_len << "B"
                  << " end_stream=" << (t.end_stream ? 1 : 0) << "]"
                  << " -> emitted=" << t.stream_messages_after
                  << " pending_lpm=" << t.stream_pending_after << "B"
                  << " status=" << lpmStatusName(t.stream_status) << "\n";
    }
}

OrderEvent decodeOne(const std::string& raw)
{
    OrderEvent out;
    std::string err;
    require(decodeOrderEvent(raw, out, err), "decodeOrderEvent: " + err);
    return out;
}

}  // namespace

int runSplitAcrossDataFramesScenario()
{
    std::cout << "=== Scenario 1: split_across_data_frames ===\n";

    // 先证明裸 Protobuf 自身没有消息定界能力：拼接两条编码结果会被当成同一条消息覆盖标量字段。
    const OrderEvent e1{101, "BTC-USDT", -425, std::string(41, 'A')};
    const OrderEvent e2{102, "ETH-USDT", 880, "ok!"};
    const std::string p1 = encodeOrderEvent(e1);
    const std::string p2 = encodeOrderEvent(e2);

    OrderEvent merged;
    std::string err;
    require(decodeOrderEvent(p1 + p2, merged, err), "raw concatenated protobuf decodes as single message");
    require(merged.seq == 102 && merged.symbol == "ETH-USDT" && merged.price_ticks == 880,
            "raw protobuf merge overwrites earlier scalar fields");
    std::cout << "[raw proto concat] len1=" << p1.size() << "B + len2=" << p2.size()
              << "B -> merged seq=" << merged.seq << " symbol=" << merged.symbol
              << " (msg1 lost without LPM)\n";

    const std::string lpm1 = encodeLpm(p1, false);
    const std::string lpm2 = encodeLpm(p2, false);
    const std::string stream1_lpm = lpm1 + lpm2;
    const auto data_frames = sliceIntoDataFrames(/*stream_id=*/1, stream1_lpm, /*max_frame_size=*/16, true);

    std::string wire = encodeHttp2Frame(Http2FrameType::kHeaders, http2_flags::kEndHeaders, 1, "H1");
    for (const auto& f : data_frames) {
        wire += f;
    }

    std::cout << "[encode] lpm1=" << lpm1.size() << "B lpm2=" << lpm2.size()
              << "B total=" << stream1_lpm.size() << "B -> data_frames=" << data_frames.size()
              << " (max_frame_size=16)\n";

    // 用 5 字节 TCP 读取块制造与 9B HTTP/2 帧头、5B LPM 头都不对齐的传输分片。
    Http2ConnectionDemuxer demuxer(64);
    transferOverSocketPair(wire, /*writer_slice=*/7, /*reader_chunk=*/5, demuxer);
    printTraces(demuxer.traces());

    const auto* s1 = demuxer.findStream(1);
    require(s1 != nullptr, "stream 1 present");
    require(demuxer.traces().size() == 6, "6 DATA frames expected");
    require(demuxer.traces()[3].stream_messages_after == 1 &&
                demuxer.traces()[3].stream_pending_after == 1,
            "DATA#4 completes msg1 and holds 1st byte of msg2 LPM header");
    require(s1->end_stream_seen && s1->deframer.status() == LpmStatus::kOk, "stream 1 cleanly finished");
    require(s1->deframer.totalPendingBytes() == 0, "no trailing LPM bytes");
    require(s1->deframer.messagesEmitted() == 2, "2 OrderEvents decoded");

    const OrderEvent got1 = decodeOne(s1->deframer.messages()[0]);
    const OrderEvent got2 = decodeOne(s1->deframer.messages()[1]);
    require(got1 == e1 && got2 == e2, "decoded messages match field-for-field");

    std::cout << "PASS: Scenario 1 verified 1 large msg across 4 DATA frames + split 5B LPM header across frame#4/#5.\n";
    return 0;
}

int runCoalescedAndInterleavedStreamsScenario()
{
    std::cout << "=== Scenario 2: coalesced_and_interleaved_streams ===\n";

    const OrderEvent m1{1, "SOL", 10, "a"};
    const OrderEvent m2{};  // 全默认 proto3 消息：编码后 0 字节，LPM 仅 5 字节头
    const OrderEvent m3{3, "ADA", -5, "bbb"};
    const OrderEvent m4{4, "DOT", 77, "coalesced-tail"};
    const OrderEvent s3_msg{99, "XRP", 33, "interleaved-stream-3"};

    const std::string p2 = encodeOrderEvent(m2);
    require(p2.empty(), "default proto3 message encodes to 0 bytes");

    const std::string lpm_1_to_3 =
        encodeLpm(encodeOrderEvent(m1)) + encodeLpm(p2) + encodeLpm(encodeOrderEvent(m3));
    const std::string lpm4 = encodeLpm(encodeOrderEvent(m4));

    // Stream 1 DATA#1：塞入 3 条完整 LPM（含 0 字节 proto3 消息）+ 第 4 条 LPM 的前 3 字节帧头。
    const std::string data1_s1_payload = lpm_1_to_3 + lpm4.substr(0, 3);
    const std::string data2_s1_payload = lpm4.substr(3);
    const std::string data_s3_payload = encodeLpm(encodeOrderEvent(s3_msg));

    std::string wire;
    wire += encodeHttp2Frame(Http2FrameType::kHeaders, http2_flags::kEndHeaders, 1, "H1");
    wire += encodeHttp2Frame(Http2FrameType::kHeaders, http2_flags::kEndHeaders, 3, "H3");
    wire += encodeHttp2Frame(Http2FrameType::kData, http2_flags::kNone, 1, data1_s1_payload);
    wire += encodeHttp2Frame(Http2FrameType::kData,
                             http2_flags::kEndStream | http2_flags::kPadded,
                             3,
                             data_s3_payload,
                             /*pad_length=*/5);
    wire += encodeHttp2Frame(Http2FrameType::kData, http2_flags::kEndStream, 1, data2_s1_payload);

    Http2ConnectionDemuxer demuxer(256);
    transferOverSocketPair(wire, /*writer_slice=*/11, /*reader_chunk=*/7, demuxer);
    printTraces(demuxer.traces());

    require(demuxer.traces().size() == 3, "3 DATA frames observed");
    require(demuxer.traces()[0].stream_id == 1 && demuxer.traces()[0].stream_messages_after == 3 &&
                demuxer.traces()[0].stream_pending_after == 3,
            "DATA#1 on stream 1 emits 3 messages (including 0B proto3) and keeps 3B header prefix");
    require(demuxer.traces()[1].stream_id == 3 && demuxer.traces()[1].stream_messages_after == 1 &&
                demuxer.traces()[1].stream_pending_after == 0,
            "PADDED DATA on interleaved stream 3 decodes intact");
    require(demuxer.traces()[2].stream_id == 1 && demuxer.traces()[2].stream_messages_after == 4 &&
                demuxer.traces()[2].stream_pending_after == 0,
            "DATA#2 on stream 1 completes message #4");

    const auto* s1 = demuxer.findStream(1);
    const auto* s3 = demuxer.findStream(3);
    require(decodeOne(s1->deframer.messages()[0]) == m1, "s1 msg0");
    require(decodeOne(s1->deframer.messages()[1]) == m2, "s1 msg1 (0B proto3)");
    require(decodeOne(s1->deframer.messages()[2]) == m3, "s1 msg2");
    require(decodeOne(s1->deframer.messages()[3]) == m4, "s1 msg3");
    require(decodeOne(s3->deframer.messages()[0]) == s3_msg, "s3 msg0");

    std::cout << "PASS: Scenario 2 verified 3 coalesced LPMs (with 0B proto3), 3B partial header, PADDED stream 3, and isolation.\n";
    return 0;
}

int runLimitsCompressionAndTruncationScenario()
{
    std::cout << "=== Scenario 3: limits_compression_and_truncation ===\n";

    // A. Compressed-Flag=1 成功解压与未协商拒绝；flag=2 非法值拦截。
    const OrderEvent big{7, "AVAX", 1200, std::string(96, 'Z')};
    const std::string raw_proto = encodeOrderEvent(big);
    const std::string compressed_lpm = encodeLpm(raw_proto, /*compress=*/true);
    require(compressed_lpm.size() < raw_proto.size() + 5, "RLE shrinks repetitive payload");

    std::string wire_comp = encodeHttp2Frame(Http2FrameType::kHeaders, http2_flags::kEndHeaders, 1, "H1");
    for (const auto& f : sliceIntoDataFrames(1, compressed_lpm, 12, true)) {
        wire_comp += f;
    }

    Http2ConnectionDemuxer demux_comp(64, LpmConfig{256, /*compression_enabled=*/true});
    transferOverSocketPair(wire_comp, 9, 4, demux_comp);
    const auto* ok_stream = demux_comp.findStream(1);
    require(ok_stream != nullptr && ok_stream->deframer.status() == LpmStatus::kOk &&
                ok_stream->deframer.compressedMessages() == 1,
            "compressed LPM accepted when negotiated");
    require(decodeOne(ok_stream->deframer.messages()[0]) == big, "decompressed proto matches");
    std::cout << "[compression=on] raw_lpm=" << (raw_proto.size() + 5)
              << "B compressed_lpm=" << compressed_lpm.size() << "B -> decoded OK\n";

    Http2ConnectionDemuxer demux_nocomp(64, LpmConfig{256, /*compression_enabled=*/false});
    transferOverSocketPair(wire_comp, 9, 4, demux_nocomp);
    require(demux_nocomp.findStream(1)->deframer.status() == LpmStatus::kInternalCompressionUnsupported,
            "compressed LPM rejected when compression not negotiated");
    std::cout << "[compression=off] status="
              << lpmStatusName(demux_nocomp.findStream(1)->deframer.status()) << "\n";

    LpmDeframer bad_flag_deframer;
    const std::string bad_flag_lpm = std::string("\x02\x00\x00\x00\x03", 5) + "abc";
    require(bad_flag_deframer.feedBytes(reinterpret_cast<const uint8_t*>(bad_flag_lpm.data()),
                                        bad_flag_lpm.size()) == LpmStatus::kInternalInvalidFlag,
            "Compressed-Flag=2 must be rejected");
    std::cout << "[flag=2] status=" << lpmStatusName(bad_flag_deframer.status()) << "\n";

    // B. 超限长度头（max_message_bytes=64，声明 512）：读完 5 字节头立刻拒绝，峰值缓冲 <= 5B。
    std::string oversize_lpm;
    oversize_lpm.push_back('\x00');
    oversize_lpm.push_back('\x00');
    oversize_lpm.push_back('\x00');
    oversize_lpm.push_back('\x02');
    oversize_lpm.push_back('\x00');  // 512 bytes
    oversize_lpm.append(10, 'X');

    Http2ConnectionDemuxer demux_limit(64, LpmConfig{64, true});
    std::string wire_over = encodeHttp2Frame(Http2FrameType::kData, http2_flags::kEndStream, 5, oversize_lpm);
    transferOverSocketPair(wire_over, 8, 5, demux_limit);
    const auto* s5 = demux_limit.findStream(5);
    require(s5 != nullptr && s5->deframer.status() == LpmStatus::kResourceExhausted,
            "declared 512B > 64B fails with RESOURCE_EXHAUSTED");
    require(s5->deframer.peakBufferedBytes() <= 5,
            "early header check avoids buffering oversized payload");
    std::cout << "[oversize max=64 declared=512] status=" << lpmStatusName(s5->deframer.status())
              << " peak_buffered=" << s5->deframer.peakBufferedBytes() << "B\n";

    // C. 截断消息遇到 END_STREAM：声明 20 字节只到 9 字节就结束流，必须报错而非静默丢弃。
    std::string trunc_lpm;
    trunc_lpm.push_back('\x00');
    trunc_lpm.push_back('\x00');
    trunc_lpm.push_back('\x00');
    trunc_lpm.push_back('\x00');
    trunc_lpm.push_back('\x14');  // 20 bytes
    trunc_lpm.append("123456789");

    Http2ConnectionDemuxer demux_trunc(64, LpmConfig{256, true});
    std::string wire_trunc = encodeHttp2Frame(Http2FrameType::kData, http2_flags::kEndStream, 7, trunc_lpm);
    transferOverSocketPair(wire_trunc, 7, 6, demux_trunc);
    const auto* s7 = demux_trunc.findStream(7);
    require(s7 != nullptr && s7->deframer.status() == LpmStatus::kInternalTruncatedMessage &&
                s7->deframer.messagesEmitted() == 0,
            "truncated LPM at END_STREAM fails loudly");
    std::cout << "[truncated declared=20 got=9 + END_STREAM] status="
              << lpmStatusName(s7->deframer.status())
              << " emitted=" << s7->deframer.messagesEmitted() << "\n";

    std::cout << "PASS: Scenario 3 verified compression flag, early size limit, and END_STREAM truncation.\n";
    return 0;
}

int runAllScenarios()
{
    if (runSplitAcrossDataFramesScenario() != 0) {
        return 1;
    }
    if (runCoalescedAndInterleavedStreamsScenario() != 0) {
        return 1;
    }
    if (runLimitsCompressionAndTruncationScenario() != 0) {
        return 1;
    }
    std::cout << "ALL DAY 022 SCENARIOS PASSED\n";
    return 0;
}
