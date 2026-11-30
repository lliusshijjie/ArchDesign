#include "cache_aside.hpp"

#include <algorithm>
#include <utility>

namespace archdesign {

CacheAside::CacheAside(Database& db, CacheConfig config)
    : db_(db), config_(std::move(config)), cache_(config_.capacity),
      bloom_(4096, 3), rng_(config_.seed) {
    // 生产里 Bloom 需要从 DB 快照/CDC 预热；否则会把已存在的 key 误判为不存在。
    for (const std::string& key : db_.keys()) bloom_.add(key);
}

CacheEntry CacheAside::make_positive(std::string value, i64 now_ms) {
    std::uniform_int_distribution<i64> jitter(0, std::max<i64>(0, config_.jitter_ms));
    const i64 ttl = config_.ttl_ms + jitter(rng_);
    const i64 stale_at = now_ms + ttl;
    return CacheEntry{std::move(value), stale_at + config_.stale_window_ms, stale_at, false};
}

void CacheAside::cache_negative(const std::string& key, i64 now_ms) {
    std::lock_guard<std::mutex> lock(mu_);
    cache_.set(key, CacheEntry{"", now_ms + config_.negative_ttl_ms, now_ms, true});
}

LookupResult CacheAside::get(const std::string& key, i64 now_ms) {
    std::optional<CacheEntry> cached;
    {
        std::lock_guard<std::mutex> lock(mu_);
        cached = cache_.get(key, now_ms, true);
        if (cached) {
            if (cached->negative) {
                if (now_ms < cached->expire_at_ms) {
                    ++negative_hits_;
                    return LookupResult{false, "", false, false};
                }
                cache_.erase(key);
            } else if (now_ms < cached->stale_at_ms) {
                ++hits_;
                return LookupResult{true, cached->value, false, false};
            } else if (now_ms < cached->expire_at_ms && config_.serve_stale) {
                ++stale_served_;
                return LookupResult{true, cached->value, true, false};
            } else {
                cache_.erase(key);
            }
        }
    }

    if (cached && cached->negative) cached.reset();
    ++misses_;  // 到这里说明缓存没有可用的 fresh 值，记一次 cache miss

    if (config_.use_bloom) {
        std::lock_guard<std::mutex> lock(mu_);
        if (!bloom_.might_contain(key)) {
            cache_.set(key, CacheEntry{"", now_ms + config_.negative_ttl_ms, now_ms, true});
            ++penetration_prevented_;
            return LookupResult{false, "", false, false};
        }
    }

    try {
        const std::optional<std::string> value = flight_.do_call(key, [&] {
            ++db_loads_;
            return db_.get(key);
        });

        if (value) {
            std::lock_guard<std::mutex> lock(mu_);
            cache_.set(key, make_positive(*value, now_ms));
            bloom_.add(key);
            return LookupResult{true, *value, false, false};
        }

        cache_negative(key, now_ms);
        return LookupResult{false, "", false, false};
    } catch (...) {
        // DB 挂了：如果还有 stale 值，降级返回；否则把错误抛给调用方。
        if (cached && !cached->negative && config_.serve_stale &&
            now_ms - cached->expire_at_ms <= config_.stale_window_ms) {
            ++degraded_;
            return LookupResult{true, cached->value, true, true};
        }
        throw;
    }
}

void CacheAside::set(const std::string& key, std::string value, i64 now_ms) {
    (void)now_ms;
    db_.set(key, std::move(value));
    {
        std::lock_guard<std::mutex> lock(mu_);
        cache_.erase(key);
        bloom_.add(key);
    }
    ++writes_;
}

bool CacheAside::del(const std::string& key) {
    const bool removed = db_.del(key);
    {
        std::lock_guard<std::mutex> lock(mu_);
        cache_.erase(key);
    }
    ++writes_;
    return removed;
}

void CacheAside::refresh(const std::string& key, i64 now_ms) {
    const std::optional<std::string> value = flight_.do_call(key, [&] {
        ++db_loads_;
        return db_.get(key);
    });

    if (value) {
        std::lock_guard<std::mutex> lock(mu_);
        cache_.set(key, make_positive(*value, now_ms));
        bloom_.add(key);
    } else {
        cache_negative(key, now_ms);
    }
}

std::optional<CacheEntry> CacheAside::peek(const std::string& key) const {
    std::lock_guard<std::mutex> lock(mu_);
    return cache_.peek(key);
}

CacheStats CacheAside::stats() const {
    return CacheStats{hits_.load(), misses_.load(), db_loads_.load(), negative_hits_.load(),
                      stale_served_.load(), degraded_.load(), penetration_prevented_.load(),
                      writes_.load()};
}

std::size_t CacheAside::cache_size() const {
    std::lock_guard<std::mutex> lock(mu_);
    return cache_.size();
}

const CacheConfig& CacheAside::config() const { return config_; }

}  // namespace archdesign
