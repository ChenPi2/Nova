// nova/web/token_bucket.h —— 令牌桶限流（header-only）
// 原理：桶容量 burst，按 rate 个/秒匀速补令牌；请求来了取走 1 个，取不到就拒绝。
// 与漏桶的区别：令牌桶允许"攒"令牌，因此允许突发流量（burst），漏桶严格匀速。
#pragma once

#include <algorithm>
#include <chrono>
#include <mutex>
#include <string>
#include <unordered_map>

namespace nova {

class TokenBucketLimiter {
public:
    using Clock = std::chrono::steady_clock;

    TokenBucketLimiter(double rate_per_sec, double burst, size_t max_keys = 200000)
        : rate_(rate_per_sec <= 0.0 ? 1.0 : rate_per_sec),
          burst_(burst <= 0.0 ? 1.0 : burst),
          max_keys_(max_keys) {}

    // 返回 true = 放行，false = 触发限流
    bool allow(const std::string& key, double cost = 1.0) {
        Clock::time_point now = Clock::now();
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = buckets_.find(key);
        if (it == buckets_.end()) {
            if (buckets_.size() >= max_keys_) {
                evict_locked(now);
            }
            Bucket fresh;
            fresh.tokens = burst_;
            fresh.last_refill = now;
            fresh.last_seen = now;
            it = buckets_.emplace(key, fresh).first;
        }

        Bucket& b = it->second;
        double elapsed = std::chrono::duration<double>(now - b.last_refill).count();
        b.last_refill = now;
        b.last_seen = now;
        b.tokens = std::min(burst_, b.tokens + elapsed * rate_);

        if (b.tokens >= cost) {
            b.tokens -= cost;
            return true;
        }
        return false;
    }

    // 剩余令牌数（调试 / 响应头 X-RateLimit-Remaining 用）
    double remaining(const std::string& key) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = buckets_.find(key);
        if (it == buckets_.end()) return burst_;
        return it->second.tokens;
    }

    size_t key_count() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return buckets_.size();
    }

    double rate() const { return rate_; }
    double burst() const { return burst_; }

private:
    struct Bucket {
        double tokens = 0.0;
        Clock::time_point last_refill;
        Clock::time_point last_seen;
    };

    // 简单淘汰：删除最久未访问的 10%，防止 key 无限增长（内存泄漏兜底）
    void evict_locked(Clock::time_point now) {
        (void)now;
        size_t drop = std::max<size_t>(1, buckets_.size() / 10);
        while (drop-- > 0 && !buckets_.empty()) {
            auto oldest = buckets_.begin();
            for (auto it = buckets_.begin(); it != buckets_.end(); ++it) {
                if (it->second.last_seen < oldest->second.last_seen) oldest = it;
            }
            buckets_.erase(oldest);
        }
    }

    double rate_;
    double burst_;
    size_t max_keys_;
    mutable std::mutex mutex_;
    std::unordered_map<std::string, Bucket> buckets_;
};

}  // namespace nova
