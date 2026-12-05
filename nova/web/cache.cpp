#include "cache.h"

#include <chrono>
#include <cstdlib>
#include <mutex>
#include <unordered_map>

#include "../common/logger.h"

#ifdef NOVA_WITH_REDIS
#include <hiredis/hiredis.h>
#endif

namespace nova {

namespace {
int64_t now_seconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}
}  // namespace

// ---------------------------------------------------------------------------
// 进程内内存缓存（默认实现，带 TTL + 容量上限）
// ---------------------------------------------------------------------------
class MemoryCache : public Cache {
public:
    explicit MemoryCache(size_t max_entries) : max_entries_(max_entries) {}

    bool get(const std::string& key, std::string* value) override {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = map_.find(key);
        if (it == map_.end()) return false;
        if (expired(it->second)) {
            map_.erase(it);
            return false;
        }
        if (value != nullptr) *value = it->second.value;
        return true;
    }

    void set(const std::string& key, const std::string& value, int ttl_seconds) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (map_.size() >= max_entries_ && map_.find(key) == map_.end()) {
            sweep_locked();
        }
        Entry e;
        e.value = value;
        e.expire_at = ttl_seconds > 0 ? now_seconds() + ttl_seconds : 0;
        map_[key] = std::move(e);
    }

    void del(const std::string& key) override {
        std::lock_guard<std::mutex> lock(mutex_);
        map_.erase(key);
    }

    long long incr(const std::string& key, int ttl_seconds) override {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = map_.find(key);
        if (it == map_.end() || expired(it->second)) {
            Entry e;
            e.value = "1";
            e.expire_at = ttl_seconds > 0 ? now_seconds() + ttl_seconds : 0;
            map_[key] = std::move(e);
            return 1;
        }
        long long v = std::strtoll(it->second.value.c_str(), nullptr, 10) + 1;
        it->second.value = std::to_string(v);
        return v;
    }

    const char* name() const override { return "memory"; }

    size_t size() {
        std::lock_guard<std::mutex> lock(mutex_);
        return map_.size();
    }

private:
    struct Entry {
        std::string value;
        int64_t expire_at = 0;  // 0 表示永不过期
    };

    bool expired(const Entry& e) const {
        return e.expire_at != 0 && now_seconds() >= e.expire_at;
    }

    // 先清过期，再腾不出空间就随机丢 10%
    void sweep_locked() {
        for (auto it = map_.begin(); it != map_.end();) {
            if (expired(it->second)) {
                it = map_.erase(it);
            } else {
                ++it;
            }
        }
        size_t drop = map_.size() / 10 + 1;
        auto it = map_.begin();
        while (drop-- > 0 && it != map_.end()) {
            it = map_.erase(it);
        }
    }

    std::unordered_map<std::string, Entry> map_;
    std::mutex mutex_;
    size_t max_entries_;
};

std::shared_ptr<Cache> Cache::create_memory(size_t max_entries) {
    return std::make_shared<MemoryCache>(max_entries);
}

// ---------------------------------------------------------------------------
// Redis 实现（可选：编译期检测到 hiredis 才编进来）
// ---------------------------------------------------------------------------
#ifdef NOVA_WITH_REDIS
class RedisCache : public Cache {
public:
    RedisCache(const std::string& host, int port, const std::string& password, int db)
        : host_(host), port_(port), password_(password), db_(db) {
        if (!connect()) {
            NOVA_LOG_WARN("redis connect failed, falling back to memory cache");
            fallback_ = Cache::create_memory();
        }
    }

    bool get(const std::string& key, std::string* value) override {
        if (fallback_) return fallback_->get(key, value);
        redisReply* r = run_command("GET %s", key.c_str());
        if (r == nullptr) return false;
        bool ok = false;
        if (r->type == REDIS_REPLY_STRING && value != nullptr) {
            value->assign(r->str, r->len);
            ok = true;
        }
        freeReplyObject(r);
        return ok;
    }

    void set(const std::string& key, const std::string& value, int ttl_seconds) override {
        if (fallback_) {
            fallback_->set(key, value, ttl_seconds);
            return;
        }
        redisReply* r = nullptr;
        if (ttl_seconds > 0) {
            r = run_command("SETEX %s %d %b", key.c_str(), ttl_seconds, value.data(), value.size());
        } else {
            r = run_command("SET %s %b", key.c_str(), value.data(), value.size());
        }
        if (r != nullptr) freeReplyObject(r);
    }

    void del(const std::string& key) override {
        if (fallback_) {
            fallback_->del(key);
            return;
        }
        redisReply* r = run_command("DEL %s", key.c_str());
        if (r != nullptr) freeReplyObject(r);
    }

    long long incr(const std::string& key, int ttl_seconds) override {
        if (fallback_) return fallback_->incr(key, ttl_seconds);
        redisReply* r = run_command("INCR %s", key.c_str());
        long long v = 0;
        if (r != nullptr) {
            if (r->type == REDIS_REPLY_INTEGER) v = r->integer;
            freeReplyObject(r);
        }
        if (ttl_seconds > 0 && v == 1) {
            redisReply* e = run_command("EXPIRE %s %d", key.c_str(), ttl_seconds);
            if (e != nullptr) freeReplyObject(e);
        }
        return v;
    }

    const char* name() const override { return fallback_ ? "memory(fallback)" : "redis"; }

private:
    bool connect() {
        ctx_ = redisConnect(host_.c_str(), port_);
        if (ctx_ == nullptr || ctx_->err) {
            if (ctx_ != nullptr) redisFree(ctx_);
            ctx_ = nullptr;
            return false;
        }
        if (!password_.empty()) {
            redisReply* r = static_cast<redisReply*>(redisCommand(ctx_, "AUTH %s", password_.c_str()));
            if (r == nullptr) return false;
            freeReplyObject(r);
        }
        if (db_ != 0) {
            redisReply* r = static_cast<redisReply*>(redisCommand(ctx_, "SELECT %d", db_));
            if (r == nullptr) return false;
            freeReplyObject(r);
        }
        return true;
    }

    template <typename... Args>
    redisReply* run_command(const char* fmt, Args... args) {
        if (ctx_ == nullptr) return nullptr;
        auto* r = static_cast<redisReply*>(redisCommand(ctx_, fmt, args...));
        return r;
    }

    std::string host_;
    int port_;
    std::string password_;
    int db_;
    redisContext* ctx_ = nullptr;
    std::shared_ptr<Cache> fallback_;
};

std::shared_ptr<Cache> Cache::create_redis(const std::string& host, int port,
                                           const std::string& password, int db) {
    return std::make_shared<RedisCache>(host, port, password, db);
}
#endif  // NOVA_WITH_REDIS

}  // namespace nova
