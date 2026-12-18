#pragma once

#include "event_pipe.hpp"
#include "temp_spill_file.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

class PipeRunner {
public:
    PipeRunner(int upstream_fd, int downstream_fd, const PipeConfig& cfg);
    ~PipeRunner();

    PipeRunner(const PipeRunner&) = delete;
    PipeRunner& operator=(const PipeRunner&) = delete;

    PipeStats execute();

private:
    bool epollOp(int op, int fd, std::uint32_t ev_mask);
    double elapsedMs() const;
    std::size_t currentMemBytes() const;
    void recordPeak();
    std::size_t maxQueueBytesAllowed() const;
    bool canReadMoreUpstream() const;
    bool trySpillOneFrontChunk();
    void readFromUpstream();
    bool loadNextOutChunk();
    void writeToDownstream();
    void maybeResumeUpstream();
    void syncDownstreamWriteInterest();
    void checkCompletion();

    int upstream_fd_ = -1;
    int downstream_fd_ = -1;
    int epoll_fd_ = -1;
    PipeConfig cfg_;
    std::size_t max_mem_bytes_ = 0;

    TempSpillFile spill_file_;
    std::deque<std::vector<char>> mem_queue_;
    std::vector<char> in_flight_out_;
    std::size_t in_flight_off_ = 0;
    std::size_t mem_queue_bytes_ = 0;
    std::size_t peak_mem_bytes_ = 0;

    bool upstream_eof_ = false;
    bool upstream_paused_ = false;
    bool downstream_want_write_ = false;
    bool done_ = false;
    bool io_error_ = false;

    std::size_t total_in_ = 0;
    std::size_t total_out_ = 0;
    std::size_t downstream_eagain_ = 0;
    std::size_t upstream_pauses_ = 0;
    double upstream_done_ms_ = 0.0;
    double downstream_done_ms_ = 0.0;
    std::chrono::steady_clock::time_point start_tp_;
};
