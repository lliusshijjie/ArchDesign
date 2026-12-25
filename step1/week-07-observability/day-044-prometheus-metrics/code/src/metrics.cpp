#include "metrics.hpp"

#include <algorithm>
#include <utility>

namespace archdesign {

void Counter::inc(double delta) {
    if (delta > 0.0) value_ += delta;
}

double Counter::value() const { return value_; }

double Counter::compute_increase(double v1, double v2) {
    // 处理进程重启引起的 counter reset（v2 < v1）。
    if (v2 < v1) return v2;
    return v2 - v1;
}

double Counter::compute_rate(double v1, double v2, double dt_sec) {
    if (dt_sec <= 0.0) return 0.0;
    return compute_increase(v1, v2) / dt_sec;
}

void Gauge::set(double v) { value_ = v; }
void Gauge::inc(double delta) { value_ += delta; }
void Gauge::dec(double delta) { value_ -= delta; }
double Gauge::value() const { return value_; }

Histogram::Histogram(std::vector<double> upper_bounds) : bounds_(std::move(upper_bounds)) {
    std::sort(bounds_.begin(), bounds_.end());
    bounds_.erase(std::unique(bounds_.begin(), bounds_.end()), bounds_.end());
    buckets_.assign(bounds_.size() + 1, 0);
    exemplars_.resize(bounds_.size() + 1);
}

void Histogram::observe(double value, std::optional<Exemplar> exemplar) {
    sum_ += value;
    ++count_;
    std::size_t first_match = bounds_.size();
    for (std::size_t i = 0; i < bounds_.size(); ++i) {
        if (value <= bounds_[i]) {
            if (first_match == bounds_.size()) first_match = i;
            ++buckets_[i];
        }
    }
    ++buckets_.back();  // +Inf
    if (exemplar.has_value()) {
        exemplars_[first_match] = std::move(exemplar);
    }
}

double Histogram::quantile(double q) const {
    if (count_ == 0 || bounds_.empty()) return 0.0;
    if (q <= 0.0) return bounds_.front();
    if (q >= 1.0) return bounds_.back();

    const double rank = q * static_cast<double>(count_);
    std::size_t b = 0;
    while (b < buckets_.size() - 1 && static_cast<double>(buckets_[b]) < rank) {
        ++b;
    }

    // 落在 +Inf 桶时返回最大有限上界（与 Prometheus histogram_quantile 一致）。
    if (b >= bounds_.size()) return bounds_.back();
    if (b == 0 && bounds_.front() <= 0.0) return bounds_.front();

    const double bucket_start = (b == 0) ? 0.0 : bounds_[b - 1];
    const double bucket_end = bounds_[b];
    const double prev_count = (b == 0) ? 0.0 : static_cast<double>(buckets_[b - 1]);
    const double cur_count = static_cast<double>(buckets_[b]);
    const double delta = cur_count - prev_count;
    if (delta <= 0.0) return bucket_end;
    return bucket_start + (bucket_end - bucket_start) * ((rank - prev_count) / delta);
}

bool Histogram::merge(const Histogram& other) {
    if (bounds_ != other.bounds_) return false;
    for (std::size_t i = 0; i < buckets_.size(); ++i) {
        buckets_[i] += other.buckets_[i];
        if (other.exemplars_[i].has_value()) {
            exemplars_[i] = other.exemplars_[i];
        }
    }
    sum_ += other.sum_;
    count_ += other.count_;
    return true;
}

const std::vector<double>& Histogram::bounds() const { return bounds_; }
const std::vector<std::uint64_t>& Histogram::cumulative_buckets() const { return buckets_; }
const std::vector<std::optional<Exemplar>>& Histogram::exemplars() const { return exemplars_; }
double Histogram::sum() const { return sum_; }
std::uint64_t Histogram::count() const { return count_; }

}  // namespace archdesign
