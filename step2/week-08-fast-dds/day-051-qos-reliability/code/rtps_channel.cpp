#include "rtps_channel.hpp"

#include "qos_matcher.hpp"

#include <stdexcept>

RtpsChannel::RtpsChannel(const EndpointQos& writer_qos,
                         const EndpointQos& reader_qos,
                         bool start_attached)
    : writer_qos_(writer_qos),
      reader_qos_(reader_qos),
      compatible_(QosMatcher::checkRxo(writer_qos, reader_qos).compatible),
      reader_attached_(start_attached)
{
}

void RtpsChannel::setDroppedSequences(std::set<int64_t> dropped)
{
    dropped_seqs_ = std::move(dropped);
}

void RtpsChannel::publish(const std::string& payload)
{
    const RtpsSample sample{next_seq_++, payload};
    writer_history_[sample.seq] = sample;

    if (!compatible_ || !reader_attached_) {
        return;
    }

    // Drop on initial transmission if seq is marked lost.
    if (dropped_seqs_.count(sample.seq) != 0) {
        dropped_seqs_.erase(sample.seq);
        return;
    }

    if (reader_qos_.reliability == ReliabilityKind::BestEffort) {
        delivered_.push_back(sample);
        next_expected_seq_ = sample.seq + 1;
    } else {
        reader_reorder_buffer_[sample.seq] = sample;
        deliverInOrder();
    }
}

void RtpsChannel::attachLateJoiner()
{
    reader_attached_ = true;
    if (!compatible_) {
        return;
    }
    if (writer_qos_.durability == DurabilityKind::TransientLocal &&
        reader_qos_.durability == DurabilityKind::TransientLocal) {
        for (const auto& [seq, sample] : writer_history_) {
            (void)seq;
            if (reader_qos_.reliability == ReliabilityKind::Reliable) {
                reader_reorder_buffer_[sample.seq] = sample;
            } else {
                delivered_.push_back(sample);
            }
        }
        if (reader_qos_.reliability == ReliabilityKind::Reliable) {
            deliverInOrder();
        } else {
            next_expected_seq_ = next_seq_;
        }
    } else {
        // Volatile skips historical samples published before join.
        next_expected_seq_ = next_seq_;
    }
}

std::size_t RtpsChannel::runHeartbeatAckNackRepair()
{
    if (!compatible_ || writer_qos_.reliability != ReliabilityKind::Reliable ||
        reader_qos_.reliability != ReliabilityKind::Reliable) {
        return 0;
    }
    ++heartbeat_count_;

    std::vector<int64_t> missing;
    for (int64_t seq = next_expected_seq_; seq < next_seq_; ++seq) {
        if (reader_reorder_buffer_.count(seq) == 0 && writer_history_.count(seq) != 0) {
            missing.push_back(seq);
        }
    }
    if (missing.empty()) {
        return 0;
    }

    ++acknack_count_;
    std::size_t repaired = 0;
    for (int64_t seq : missing) {
        reader_reorder_buffer_[seq] = writer_history_.at(seq);
        ++retransmission_count_;
        ++repaired;
    }
    deliverInOrder();
    return repaired;
}

void RtpsChannel::deliverInOrder()
{
    while (true) {
        auto it = reader_reorder_buffer_.find(next_expected_seq_);
        if (it == reader_reorder_buffer_.end()) {
            break;
        }
        delivered_.push_back(it->second);
        reader_reorder_buffer_.erase(it);
        ++next_expected_seq_;
    }
}

const std::vector<RtpsSample>& RtpsChannel::delivered() const
{
    return delivered_;
}

std::size_t RtpsChannel::retransmissionCount() const
{
    return retransmission_count_;
}

std::size_t RtpsChannel::heartbeatCount() const
{
    return heartbeat_count_;
}

std::size_t RtpsChannel::acknackCount() const
{
    return acknack_count_;
}

bool RtpsChannel::isCompatible() const
{
    return compatible_;
}
