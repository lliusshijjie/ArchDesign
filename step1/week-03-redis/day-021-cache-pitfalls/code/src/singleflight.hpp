// singleflight.hpp
//
// 同一个 key 的并发 miss 只允许一个线程真正回源；其他线程等它的结果。
// 这是缓存击穿最常用的第一道闸门（Go 的 singleflight、Caffeine 的
// loading future 都是同一类机制）。

#pragma once

#include <condition_variable>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

namespace archdesign {

class SingleFlight {
public:
    using Loader = std::function<std::optional<std::string>()>;

    std::optional<std::string> do_call(const std::string& key, Loader loader);

private:
    struct Call {
        bool done = false;
        std::optional<std::string> result;
        std::exception_ptr error;
    };

    std::mutex mu_;
    std::condition_variable cv_;
    std::unordered_map<std::string, std::shared_ptr<Call>> calls_;
};

}  // namespace archdesign
