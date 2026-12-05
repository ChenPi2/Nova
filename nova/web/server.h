// nova/web/server.h —— HTTP 服务器主体
// 线程模型：主线程 epoll_wait 只做事件分发；工作线程做解析/路由/生成响应/写回。
// 用 EPOLLONESHOT 保证同一连接同一时刻只被一个线程处理，避免并发读写同一连接。
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include "../http/http_request.h"
#include "../http/static_files.h"
#include "../net/buffer.h"
#include "../net/event_loop.h"
#include "../net/thread_pool.h"
#include "cache.h"
#include "context.h"
#include "router.h"
#include "token_bucket.h"

namespace nova {

struct ServerConfig {
    std::string bind_addr = "0.0.0.0";
    int port = 8080;
    int thread_num = 4;
    std::string static_root = "./www";
    int max_connections = 10000;
    int idle_timeout_sec = 60;
    size_t max_body_bytes = 8u * 1024 * 1024;
    std::string jwt_secret = "change-me-in-production";
    int jwt_ttl_sec = 3600;
    double rate_limit_per_sec = 100.0;
    double rate_limit_burst = 200.0;
    bool enable_cors = true;
    bool enable_rate_limit = true;
    int keepalive_max_requests = 1000;
};

class Server {
public:
    explicit Server(ServerConfig config);
    ~Server();

    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    bool init();
    void run();
    void stop() { loop_.stop(); }

    Router& router() { return router_; }
    const ServerConfig& config() const { return config_; }
    std::shared_ptr<Cache> cache() const { return cache_; }
    std::shared_ptr<StaticFileHandler> static_files() const { return static_files_; }
    std::shared_ptr<TokenBucketLimiter> limiter() const { return limiter_; }

    // 换成外部缓存（例如 Redis）。必须在 init() 之前调用。
    void set_cache(std::shared_ptr<Cache> cache) { cache_ = std::move(cache); }

    uint64_t total_requests() const { return total_requests_.load(std::memory_order_relaxed); }
    uint64_t active_connections() const {
        return active_connections_.load(std::memory_order_relaxed);
    }

    // 子类 / 外部注册路由的入口（main.cpp 调用 UserApi::register_routes）
    void install_default_middleware();

private:
    struct Connection {
        int fd = -1;
        Buffer in;
        Buffer out;
        HttpParser parser;
        std::chrono::steady_clock::time_point last_active;
        std::string client_ip;
        int request_count = 0;
        bool close_after_write = false;
        bool write_error = false;
        bool closed = false;
        std::mutex mutex;  // 保护本连接的状态（同一时刻只有 1 个 worker 处理）
    };
    using ConnPtr = std::shared_ptr<Connection>;

    void on_io_event(int fd, uint32_t events);
    void accept_connections();
    void dispatch(const ConnPtr& conn, uint32_t events);
    void handle_readable(const ConnPtr& conn);
    bool flush_output(const ConnPtr& conn);
    void process_buffer(const ConnPtr& conn);
    void append_response(const ConnPtr& conn, const HttpResponse& res, bool keep_alive);
    void close_connection(const ConnPtr& conn, const char* reason);
    void rearm(const ConnPtr& conn);
    void on_timer();
    void handle_fallback(Context& ctx);

    ServerConfig config_;
    EventLoop loop_;
    std::unique_ptr<ThreadPool> pool_;
    Router router_;
    std::shared_ptr<StaticFileHandler> static_files_;
    std::shared_ptr<Cache> cache_;
    std::shared_ptr<TokenBucketLimiter> limiter_;

    int listen_fd_ = -1;
    std::atomic<uint64_t> total_requests_{0};
    std::atomic<uint64_t> active_connections_{0};

    std::mutex conns_mutex_;
    std::unordered_map<int, ConnPtr> conns_;
};

}  // namespace nova
