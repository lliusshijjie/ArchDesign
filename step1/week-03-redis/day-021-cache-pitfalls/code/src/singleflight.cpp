#include "singleflight.hpp"

#include <utility>

namespace archdesign {

std::optional<std::string> SingleFlight::do_call(const std::string& key, Loader loader) {
    std::shared_ptr<Call> call;
    {
        std::unique_lock<std::mutex> lock(mu_);
        auto it = calls_.find(key);
        if (it != calls_.end()) {
            call = it->second;
            cv_.wait(lock, [&] { return call->done; });
            if (call->error) std::rethrow_exception(call->error);
            return call->result;
        }

        call = std::make_shared<Call>();
        calls_[key] = call;
    }

    try {
        call->result = loader();
    } catch (...) {
        call->error = std::current_exception();
    }

    {
        std::lock_guard<std::mutex> lock(mu_);
        call->done = true;
        calls_.erase(key);
    }
    cv_.notify_all();

    if (call->error) std::rethrow_exception(call->error);
    return call->result;
}

}  // namespace archdesign
