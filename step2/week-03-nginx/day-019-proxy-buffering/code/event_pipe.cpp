#include "event_pipe.hpp"
#include "temp_spill_file.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <deque>
#include <fcntl.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

namespace {

bool setNonBlocking(int fd)
{
    const int flags = ::fcntl(fd, F_GETFL, 0);
    return flags >= 0 && ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

class PipeRunner {
public:
    PipeRunner(int upstream_fd, int downstream_fd, const PipeConfig& cfg)
        : upstream_fd_(upstream_fd)
        , downstream_fd_(downstream_fd)
        , cfg_(cfg)
        , max_mem_bytes_(cfg.buf_size * std::max<std::size_t>(cfg.max_mem_buffers, 2))
        , spill_file_(cfg.max_temp_file_size)
    {
    }

    ~PipeRunner()
    {
        if (upstream_fd_ >= 0) {
            ::close(upstream_fd_);
            upstream_fd_ = -1;
        }
        if (downstream_fd_ >= 0) {
            ::close(downstream_fd_);
            downstream_fd_ = -1;
        }
        if (epoll_fd_ >= 0) {
            ::close(epoll_fd_);
            epoll_fd_ = -1;
        }
    }

    PipeStats execute()
    {
        PipeStats stats;
        start_tp_ = std::chrono::steady_clock::now();

        if (!setNonBlocking(upstream_fd_) || !setNonBlocking(downstream_fd_)) {
            return stats;
        }
        epoll_fd_ = ::epoll_create1(EPOLL_CLOEXEC);
        if (epoll_fd_ < 0) {
            return stats;
        }

        if (!epollOp(EPOLL_CTL_ADD, upstream_fd_, EPOLLIN | EPOLLRDHUP) ||
            !epollOp(EPOLL_CTL_ADD, downstream_fd_, EPOLLRDHUP)) {
            return stats;
        }

        epoll_event events[8];
        while (!done_) {
            const int n = ::epoll_wait(epoll_fd_, events, 8, 2000);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }
            if (n == 0) {
                break;
            }

            // Mirror ngx_event_pipe: drain downstream first to free RAM before pulling more upstream data.
            for (int i = 0; i < n; ++i) {
                if (events[i].data.fd == downstream_fd_ && (events[i].events & EPOLLOUT)) {
                    writeToDownstream();
                }
            }
            for (int i = 0; i < n; ++i) {
                if (events[i].data.fd == upstream_fd_) {
                    readFromUpstream();
                }
            }

            // Try flushing newly buffered chunks right away without waiting for another epoll cycle.
            writeToDownstream();
            maybeResumeUpstream();
            syncDownstreamWriteInterest();
            checkCompletion();
        }

        stats.ok = done_ && !io_error_;
        stats.total_bytes_in = total_in_;
        stats.total_bytes_out = total_out_;
        stats.peak_mem_bytes = peak_mem_bytes_;
        stats.temp_bytes_written = spill_file_.bytesWritten();
        stats.temp_file_created = spill_file_.created();
        stats.temp_file_path = spill_file_.path();
        stats.downstream_eagain_count = downstream_eagain_;
        stats.upstream_read_pauses = upstream_pauses_;
        stats.upstream_done_ms = upstream_done_ms_;
        stats.downstream_done_ms = downstream_done_ms_;
        spill_file_.closeAndUnlink();
        return stats;
    }

private:
    bool epollOp(int op, int fd, std::uint32_t ev_mask)
    {
        epoll_event ev{};
        ev.events = ev_mask;
        ev.data.fd = fd;
        return ::epoll_ctl(epoll_fd_, op, fd, &ev) == 0;
    }

    double elapsedMs() const
    {
        const auto now = std::chrono::steady_clock::now();
        return std::chrono::duration<double, std::milli>(now - start_tp_).count();
    }

    std::size_t currentMemBytes() const
    {
        return mem_queue_bytes_ + in_flight_out_.size();
    }

    void recordPeak()
    {
        const std::size_t total = currentMemBytes();
        if (total > peak_mem_bytes_) {
            peak_mem_bytes_ = total;
        }
    }

    std::size_t maxQueueBytesAllowed() const
    {
        // When unread temp bytes exist, reserve one staging buffer for in_flight_out_
        // so draining disk never exceeds max_mem_bytes_ or deadlocks if disk cap fills.
        if (spill_file_.unreadBytes() > 0) {
            return max_mem_bytes_ - cfg_.buf_size;
        }
        return max_mem_bytes_;
    }

    bool canReadMoreUpstream() const
    {
        if (spill_file_.unreadBytes() > 0) {
            return mem_queue_bytes_ + cfg_.buf_size <= maxQueueBytesAllowed();
        }
        return currentMemBytes() + cfg_.buf_size <= max_mem_bytes_;
    }

    bool trySpillOneFrontChunk()
    {
        if (mem_queue_.empty() || cfg_.max_temp_file_size == 0) {
            return false;
        }
        const auto& front = mem_queue_.front();
        if (spill_file_.remainingCapacity() < front.size()) {
            return false;
        }
        const std::size_t written = spill_file_.append(front.data(), front.size());
        if (written != front.size()) {
            return false;
        }
        mem_queue_bytes_ -= front.size();
        mem_queue_.pop_front();
        return true;
    }

    void readFromUpstream()
    {
        while (!upstream_eof_ && !upstream_paused_) {
            while (!canReadMoreUpstream()) {
                if (!trySpillOneFrontChunk()) {
                    upstream_paused_ = true;
                    ++upstream_pauses_;
                    epollOp(EPOLL_CTL_MOD, upstream_fd_, EPOLLRDHUP);
                    return;
                }
            }

            std::vector<char> chunk(cfg_.buf_size);
            const ssize_t n = ::recv(upstream_fd_, chunk.data(), chunk.size(), 0);
            if (n > 0) {
                chunk.resize(static_cast<std::size_t>(n));
                total_in_ += chunk.size();
                mem_queue_bytes_ += chunk.size();
                mem_queue_.push_back(std::move(chunk));
                recordPeak();
            } else if (n == 0) {
                upstream_eof_ = true;
                upstream_done_ms_ = elapsedMs();
                ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, upstream_fd_, nullptr);
                ::close(upstream_fd_);
                upstream_fd_ = -1;
                return;
            } else {
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    return;
                }
                io_error_ = true;
                done_ = true;
                return;
            }
        }
    }

    bool loadNextOutChunk()
    {
        if (!in_flight_out_.empty()) {
            return true;
        }
        if (spill_file_.unreadBytes() > 0) {
            while (currentMemBytes() + cfg_.buf_size > max_mem_bytes_) {
                if (!trySpillOneFrontChunk()) {
                    break;
                }
            }
            std::vector<char> buf(cfg_.buf_size);
            const std::size_t got = spill_file_.readNext(buf.data(), buf.size());
            if (got == 0) {
                io_error_ = true;
                done_ = true;
                return false;
            }
            buf.resize(got);
            in_flight_out_ = std::move(buf);
            in_flight_off_ = 0;
            recordPeak();
            return true;
        }
        if (!mem_queue_.empty()) {
            in_flight_out_ = std::move(mem_queue_.front());
            mem_queue_bytes_ -= in_flight_out_.size();
            mem_queue_.pop_front();
            in_flight_off_ = 0;
            return true;
        }
        return false;
    }

    void writeToDownstream()
    {
        while (!done_) {
            if (!loadNextOutChunk()) {
                return;
            }
            while (in_flight_off_ < in_flight_out_.size()) {
                const ssize_t n = ::send(
                    downstream_fd_,
                    in_flight_out_.data() + in_flight_off_,
                    in_flight_out_.size() - in_flight_off_,
                    MSG_NOSIGNAL);
                if (n > 0) {
                    const std::size_t sent = static_cast<std::size_t>(n);
                    in_flight_off_ += sent;
                    total_out_ += sent;
                } else if (n < 0 && errno == EINTR) {
                    continue;
                } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                    ++downstream_eagain_;
                    return;
                } else {
                    io_error_ = true;
                    done_ = true;
                    return;
                }
            }
            in_flight_out_.clear();
            in_flight_off_ = 0;
        }
    }

    void maybeResumeUpstream()
    {
        if (upstream_paused_ && !upstream_eof_ && upstream_fd_ >= 0) {
            if (canReadMoreUpstream()) {
                upstream_paused_ = false;
                epollOp(EPOLL_CTL_MOD, upstream_fd_, EPOLLIN | EPOLLRDHUP);
            }
        }
    }

    void syncDownstreamWriteInterest()
    {
        if (done_ || downstream_fd_ < 0) {
            return;
        }
        const bool want_write =
            !in_flight_out_.empty() || !mem_queue_.empty() || spill_file_.unreadBytes() > 0;
        if (want_write != downstream_want_write_) {
            downstream_want_write_ = want_write;
            epollOp(EPOLL_CTL_MOD,
                    downstream_fd_,
                    want_write ? (EPOLLOUT | EPOLLRDHUP) : EPOLLRDHUP);
        }
    }

    void checkCompletion()
    {
        if (done_) {
            return;
        }
        if (upstream_eof_ && in_flight_out_.empty() &&
            mem_queue_.empty() && spill_file_.unreadBytes() == 0) {
            ::shutdown(downstream_fd_, SHUT_WR);
            ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, downstream_fd_, nullptr);
            ::close(downstream_fd_);
            downstream_fd_ = -1;
            downstream_done_ms_ = elapsedMs();
            done_ = true;
        }
    }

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

} // namespace

PipeStats EventPipe::run(int upstream_fd, int downstream_fd, const PipeConfig& config)
{
    PipeRunner runner(upstream_fd, downstream_fd, config);
    return runner.execute();
}
