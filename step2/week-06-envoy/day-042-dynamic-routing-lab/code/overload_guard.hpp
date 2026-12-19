#pragma once

#include <cstdint>

// 精简版过载保护守卫：支持轻度关 Keep-Alive 与重度 503 拒接新请求，并带迟滞防抖动。
class OverloadGuard {
public:
    void setPressure(double pressure);

    bool disableKeepalive() const { return disable_keepalive_; }
    bool stopAccepting() const { return stop_accepting_; }
    uint64_t rejected503Count() const { return rejected_503_; }
    void recordRejected503() { ++rejected_503_; }

private:
    bool disable_keepalive_ = false;
    bool stop_accepting_ = false;
    uint64_t rejected_503_ = 0;
};
