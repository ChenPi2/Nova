// nova/web/cache.h —— 缓存抽象层
// 默认实现：进程内内存缓存（带 TTL）。
// 可选实现：Redis（编译期检测到 hiredis 时可用），接口完全一致，业务代码不用改。
#pragma once

#include <memory>
#include <string>

namespace nova {

class Cache {
public:
    virtual ~Cache() = default;

    virtual bool get(const std::string& key, std::string* value) = 0;
    virtual void set(const std::string& key, const std::string& value, int ttl_seconds) = 0;
    virtual void del(const std::string& key) = 0;
    // 原子自增，返回自增后的值（限流计数、访问统计用）
    virtual long long incr(const std::string& key, int ttl_seconds) = 0;
    virtual const char* name() const = 0;

    static std::shared_ptr<Cache> create_memory(size_t max_entries = 100000);

#if defined(NOVA_WITH_REDIS)
    static std::shared_ptr<Cache> create_redis(const std::string& host, int port,
                                               const std::string& password = "",
                                               int db = 0);
#endif
};

}  // namespace nova
