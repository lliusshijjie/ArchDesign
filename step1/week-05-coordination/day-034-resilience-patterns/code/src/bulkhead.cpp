#include "bulkhead.hpp"

#include <algorithm>
#include <stdexcept>

namespace archdesign {

Bulkhead::Permit::Permit(Bulkhead* owner) : owner_(owner) {}

Bulkhead::Permit::Permit(Permit&& other) noexcept : owner_(other.owner_) {
    other.owner_ = nullptr;
}

Bulkhead::Permit& Bulkhead::Permit::operator=(Permit&& other) noexcept {
    if (this != &other) {
        release();
        owner_ = other.owner_;
        other.owner_ = nullptr;
    }
    return *this;
}

Bulkhead::Permit::~Permit() { release(); }

void Bulkhead::Permit::release() {
    if (owner_ != nullptr) {
        owner_->release_slot();
        owner_ = nullptr;
    }
}

Bulkhead::Bulkhead(int max_concurrent) : max_concurrent_(std::max(1, max_concurrent)) {}

std::optional<Bulkhead::Permit> Bulkhead::try_acquire() {
    if (in_flight_ >= max_concurrent_) {
        ++rejected_count_;
        return std::nullopt;
    }
    ++in_flight_;
    return Permit(this);
}

int Bulkhead::in_flight() const { return in_flight_; }

int Bulkhead::max_concurrent() const { return max_concurrent_; }

std::uint64_t Bulkhead::rejected_count() const { return rejected_count_; }

void Bulkhead::release_slot() {
    if (in_flight_ > 0) --in_flight_;
}

void BulkheadRegistry::register_pool(const std::string& service, int max_concurrent) {
    pools_[service] = std::make_unique<Bulkhead>(max_concurrent);
}

Bulkhead& BulkheadRegistry::get(const std::string& service) {
    auto it = pools_.find(service);
    if (it == pools_.end()) throw std::out_of_range("unknown bulkhead pool: " + service);
    return *it->second;
}

}  // namespace archdesign
