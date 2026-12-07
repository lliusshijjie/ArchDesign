#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace reactor_lab {

class EventLoop;

class Channel {
public:
    using EventCallback = std::function<void()>;

    static constexpr int kNew = -1;
    static constexpr int kAdded = 1;
    static constexpr int kDeleted = 2;

    Channel(EventLoop* loop, int fd, std::string name);
    ~Channel();

    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;

    void handleEvent();
    void tie(const std::shared_ptr<void>& owner);

    void setReadCallback(EventCallback cb) { read_callback_ = std::move(cb); }
    void setWriteCallback(EventCallback cb) { write_callback_ = std::move(cb); }
    void setCloseCallback(EventCallback cb) { close_callback_ = std::move(cb); }
    void setErrorCallback(EventCallback cb) { error_callback_ = std::move(cb); }

    void enableReading();
    void disableReading();
    void enableWriting();
    void disableWriting();
    void disableAll();

    void remove();

    int fd() const { return fd_; }
    const std::string& name() const { return name_; }
    std::uint32_t events() const { return events_; }
    std::uint32_t revents() const { return revents_; }
    void set_revents(std::uint32_t revents) { revents_ = revents; }
    bool isNoneEvent() const { return events_ == 0; }
    bool isReading() const { return (events_ & kReadEvent) != 0; }
    bool isWriting() const { return (events_ & kWriteEvent) != 0; }

    int index() const { return index_; }
    void set_index(int idx) { index_ = idx; }

    int handle_count() const { return handle_count_; }
    int read_count() const { return read_count_; }
    int write_count() const { return write_count_; }
    int close_count() const { return close_count_; }
    int error_count() const { return error_count_; }
    int guarded_skip_count() const { return guarded_skip_count_; }
    bool event_handling() const { return event_handling_; }

    static std::string eventsToString(std::uint32_t ev);

private:
    void update();
    void handleEventWithGuard();

    static const std::uint32_t kNoneEvent;
    static const std::uint32_t kReadEvent;
    static const std::uint32_t kWriteEvent;

    EventLoop* loop_;
    const int fd_;
    std::string name_;
    std::uint32_t events_ = 0;
    std::uint32_t revents_ = 0;
    int index_ = kNew;

    std::weak_ptr<void> tie_;
    bool tied_ = false;
    bool event_handling_ = false;
    bool added_to_loop_ = false;

    int handle_count_ = 0;
    int read_count_ = 0;
    int write_count_ = 0;
    int close_count_ = 0;
    int error_count_ = 0;
    int guarded_skip_count_ = 0;

    EventCallback read_callback_;
    EventCallback write_callback_;
    EventCallback close_callback_;
    EventCallback error_callback_;
};

} // namespace reactor_lab
