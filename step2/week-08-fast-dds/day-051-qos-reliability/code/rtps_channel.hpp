#pragma once

#include "qos_types.hpp"

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

class RtpsChannel {
public:
    RtpsChannel(const EndpointQos& writer_qos,
                const EndpointQos& reader_qos,
                bool start_attached = true);

    void setDroppedSequences(std::set<int64_t> dropped);
    void publish(const std::string& payload);
    void attachLateJoiner();

    // Reliable repair cycle: Writer sends HEARTBEAT, Reader sends ACKNACK for missing seqs.
    std::size_t runHeartbeatAckNackRepair();

    const std::vector<RtpsSample>& delivered() const;
    std::size_t retransmissionCount() const;
    std::size_t heartbeatCount() const;
    std::size_t acknackCount() const;
    bool isCompatible() const;

private:
    void deliverInOrder();

    EndpointQos writer_qos_;
    EndpointQos reader_qos_;
    bool compatible_ = false;
    bool reader_attached_ = true;

    int64_t next_seq_ = 1;
    int64_t next_expected_seq_ = 1;
    std::set<int64_t> dropped_seqs_;
    std::map<int64_t, RtpsSample> writer_history_;
    std::map<int64_t, RtpsSample> reader_reorder_buffer_;
    std::vector<RtpsSample> delivered_;

    std::size_t retransmission_count_ = 0;
    std::size_t heartbeat_count_ = 0;
    std::size_t acknack_count_ = 0;
};
