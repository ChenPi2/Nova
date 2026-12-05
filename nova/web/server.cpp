#include "server.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <vector>

#include "../common/gzip.h"
#include "../common/logger.h"
#include "../common/util.h"
#include "../http/http_response.h"
#include "middlewares.h"

namespace nova {

namespace {
constexpr uint32_t kConnEvents = EPOLLIN | EPOLLET | EPOLLONESHOT | EPOLLRDHUP;
}

Server::Server(ServerConfig config)
    : config_(std::move(config)), cache_(Cache::create_memory(100000)) {}

Server::~Server() {
    if (listen_fd_ >= 0) ::close(listen_fd_);
}

void Server::install_default_middleware() {
    // 顺序很关键：越靠前越"外层"，越靠后越贴近业务 handler。
    // 执行顺序（进入）：recovery → logger → cors → ratelimit → compress → handler
    // 返回顺序（退出）：compress → ratelimit → cors → logger → recovery
    router_.use(make_recovery_middleware());
    router_.use(make_logger_middleware());
    if (config_.enable_cors) {
        router_.use(make_cors_middleware("*"));
    }
    if (config_.enable_rate_limit && limiter_ != nullptr) {
        router_.use(make_rate_limit_middleware(limiter_));
    }
    router_.use(make_compress_middleware(1024, 6));
}

bool Server::init() {
    // 1) 监听 socket
    listen_fd_ = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (listen_fd_ < 0) {
        NOVA_LOG_ERROR(std::string("socket failed: ") + std::strerror(errno));
        return false;
    }
    int on = 1;
    ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
#ifdef SO_REUSEPORT
    ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEPORT, &on, sizeof(on));
#endif
    ::setsockopt(listen_fd_, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));

    struct sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(config_.port));
    if (::inet_pton(AF_INET, config_.bind_addr.c_str(), &addr.sin_addr) != 1) {
        NOVA_LOG_ERROR("invalid bind address: " + config_.bind_addr);
        return false;
    }
    if (::bind(listen_fd_, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
        NOVA_LOG_ERROR(std::string("bind failed: ") + std::strerror(errno));
        return false;
    }
    if (::listen(listen_fd_, SOMAXCONN) < 0) {
        NOVA_LOG_ERROR(std::string("listen failed: ") + std::strerror(errno));
        return false;
    }

    // 2) 忽略 SIGPIPE —— 往已关闭的连接写数据时不要被信号杀死（我们用 MSG_NOSIGNAL 双保险）
    ::signal(SIGPIPE, SIG_IGN);

    // 3) 事件循环
    if (!loop_.init()) return false;
    loop_.set_io_callback([this](int fd, uint32_t events) { on_io_event(fd, events); });
    if (!loop_.add_fd(listen_fd_, EPOLLIN)) return false;

    // 4) 信号：SIGINT/SIGTERM 优雅退出；SIGHUP 忽略
    if (!loop_.add_signals({SIGINT, SIGTERM, SIGQUIT, SIGHUP}, [this](int signo) {
            if (signo == SIGHUP) {
                NOVA_LOG_INFO("SIGHUP received (ignored)");
                return;
            }
            NOVA_LOG_INFO(nova::format("signal %d received, graceful shutdown...", signo));
            stop();
        })) {
        return false;
    }

    // 5) 定时器：每秒扫一次空闲连接
    if (!loop_.add_timer(1000, [this] { on_timer(); })) return false;

    // 6) 线程池（必须在 sigprocmask 之后创建，让 worker 继承被屏蔽的信号集）
    pool_ = std::make_unique<ThreadPool>(static_cast<size_t>(config_.thread_num));

    // 7) 组件
    static_files_ = std::make_shared<StaticFileHandler>(config_.static_root, true);
    // 构造时已建好默认内存缓存；这里只兜底，不能覆盖 set_cache() 注入的 Redis 后端
    if (!cache_) cache_ = Cache::create_memory(100000);
    limiter_ = std::make_shared<TokenBucketLimiter>(config_.rate_limit_per_sec,
                                                    config_.rate_limit_burst);
    install_default_middleware();

    NOVA_LOG_INFO(nova::format("server initialized: %s:%d threads=%d static_root=%s cache=%s gzip=%s",
                               config_.bind_addr.c_str(), config_.port, config_.thread_num,
                               config_.static_root.c_str(), cache_->name(),
                               gzip_available() ? "on" : "off"));
    return true;
}

void Server::on_io_event(int fd, uint32_t events) {
    if (fd == listen_fd_) {
        accept_connections();
        return;
    }
    ConnPtr conn;
    {
        std::lock_guard<std::mutex> lock(conns_mutex_);
        auto it = conns_.find(fd);
        if (it == conns_.end()) return;
        conn = it->second;
    }
    dispatch(conn, events);
}

void Server::accept_connections() {
    while (true) {
        struct sockaddr_in peer {};
        socklen_t len = sizeof(peer);
        int cfd = ::accept4(listen_fd_, reinterpret_cast<struct sockaddr*>(&peer), &len,
                            SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (cfd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            if (errno == EINTR) continue;
            if (errno == EMFILE || errno == ENFILE) {
                NOVA_LOG_WARN("too many open files, reject connection");
            } else {
                NOVA_LOG_WARN(std::string("accept4 failed: ") + std::strerror(errno));
            }
            break;
        }

        bool over_limit = false;
        {
            std::lock_guard<std::mutex> lock(conns_mutex_);
            over_limit = static_cast<int>(conns_.size()) >= config_.max_connections;
        }
        if (over_limit) {
            ::close(cfd);
            continue;
        }

        auto conn = std::make_shared<Connection>();
        conn->fd = cfd;
        conn->parser = HttpParser(config_.max_body_bytes);
        conn->last_active = std::chrono::steady_clock::now();
        char ip[INET_ADDRSTRLEN] = {0};
        ::inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof(ip));
        conn->client_ip = ip;

        if (!loop_.add_fd(cfd, kConnEvents)) {
            ::close(cfd);
            continue;
        }
        {
            std::lock_guard<std::mutex> lock(conns_mutex_);
            conns_[cfd] = conn;
        }
        active_connections_.fetch_add(1, std::memory_order_relaxed);
    }
}

void Server::dispatch(const ConnPtr& conn, uint32_t events) {
    pool_->submit([this, conn, events] {
        std::unique_lock<std::mutex> lock(conn->mutex);
        if (conn->closed) return;
        conn->last_active = std::chrono::steady_clock::now();

        if ((events & (EPOLLIN | EPOLLRDHUP | EPOLLHUP | EPOLLERR)) != 0) {
            handle_readable(conn);
        }
        if (!conn->closed && (events & EPOLLOUT) != 0) {
            flush_output(conn);
        }
        if (!conn->closed) {
            rearm(conn);
        }
    });
}

void Server::handle_readable(const ConnPtr& conn) {
    while (true) {
        ssize_t n = conn->in.read_fd(conn->fd);
        if (n > 0) continue;
        if (n == 0) {
            close_connection(conn, "peer closed");
            return;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
        if (errno == EINTR) continue;
        close_connection(conn, "read error");
        return;
    }
    process_buffer(conn);
}

bool Server::flush_output(const ConnPtr& conn) {
    while (conn->out.readable() > 0) {
        ssize_t n = ::send(conn->fd, conn->out.peek(), conn->out.readable(),
                           MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n > 0) {
            conn->out.retrieve(static_cast<size_t>(n));
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return false;  // 内核缓冲区满，等 EPOLLOUT
        }
        conn->write_error = true;
        return false;
    }
    return true;
}

void Server::append_response(const ConnPtr& conn, const HttpResponse& res, bool keep_alive) {
    conn->out.append(build_response_head(res, keep_alive));
    if (res.head_only) return;
    if (res.chunked) {
        conn->out.append(chunk_encode(res.body));
        conn->out.append(chunk_end());
    } else {
        conn->out.append(res.body);
    }
}

void Server::handle_fallback(Context& ctx) {
    const Method m = ctx.req().method;
    if (m == Method::kGet || m == Method::kHead) {
        if (static_files_->handle(ctx)) return;
    }
    ctx.json_error(404, "not found");
}

void Server::process_buffer(const ConnPtr& conn) {
    while (!conn->close_after_write && !conn->closed) {
        HttpParser::Status status = conn->parser.parse(conn->in);

        if (status == HttpParser::Status::kIncomplete) break;

        if (status == HttpParser::Status::kError) {
            HttpResponse res;
            res.status = conn->parser.error_status();
            Json body = Json::object();
            body["code"] = res.status;
            body["message"] = status_text(res.status);
            res.set_content_type("application/json; charset=utf-8");
            res.body = body.dump();
            res.set_content_length(res.body.size());
            append_response(conn, res, false);
            conn->close_after_write = true;
            flush_output(conn);
            break;
        }

        // 一条完整请求
        HttpResponse res;
        Context ctx(conn->parser.request(), res, conn->client_ip);

        conn->request_count++;
        bool keep_alive = conn->parser.request().keep_alive &&
                          conn->request_count < config_.keepalive_max_requests;

        if (!router_.handle(ctx)) {
            // 未命中路由 → 走同一套中间件 + 静态文件兜底
            run_middleware_chain(router_.middlewares(), ctx,
                                 [this](Context& c) { handle_fallback(c); });
        }

        total_requests_.fetch_add(1, std::memory_order_relaxed);
        if (ctx.res().close_connection) keep_alive = false;
        append_response(conn, ctx.res(), keep_alive);

        conn->parser.reset();
        if (!keep_alive) {
            conn->close_after_write = true;
            flush_output(conn);
            break;
        }
        if (conn->in.readable() == 0) break;
    }
    flush_output(conn);
}

void Server::close_connection(const ConnPtr& conn, const char* reason) {
    if (conn->closed) return;
    conn->closed = true;
    loop_.del_fd(conn->fd);
    ::close(conn->fd);
    {
        std::lock_guard<std::mutex> lock(conns_mutex_);
        conns_.erase(conn->fd);
    }
    active_connections_.fetch_sub(1, std::memory_order_relaxed);
    NOVA_LOG_DEBUG(nova::format("connection closed fd=%d ip=%s (%s)", conn->fd,
                                conn->client_ip.c_str(), reason));
}

void Server::rearm(const ConnPtr& conn) {
    if (conn->closed) return;
    if (conn->write_error || (conn->close_after_write && conn->out.empty())) {
        close_connection(conn, conn->write_error ? "write error" : "normal close");
        return;
    }
    uint32_t events = kConnEvents;
    if (!conn->out.empty()) events |= EPOLLOUT;
    if (!loop_.mod_fd(conn->fd, events)) {
        close_connection(conn, "rearm failed");
    }
}

void Server::on_timer() {
    const auto now = std::chrono::steady_clock::now();
    std::vector<ConnPtr> idle;

    {
        std::lock_guard<std::mutex> lock(conns_mutex_);
        for (auto& kv : conns_) {
            ConnPtr& conn = kv.second;
            // try_lock：正在被 worker 处理的连接跳过（不阻塞主线程）
            std::unique_lock<std::mutex> trylock(conn->mutex, std::try_to_lock);
            if (!trylock.owns_lock()) continue;
            auto idle_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                               now - conn->last_active)
                               .count();
            if (idle_ms > static_cast<long long>(config_.idle_timeout_sec) * 1000) {
                idle.push_back(conn);
            }
        }
    }

    for (const ConnPtr& conn : idle) {
        std::lock_guard<std::mutex> lock(conn->mutex);
        close_connection(conn, "idle timeout");
    }
}

void Server::run() {
    NOVA_LOG_INFO(nova::format("nova listening on %s:%d", config_.bind_addr.c_str(),
                               config_.port));
    loop_.loop();

    // 退出：关闭所有残留连接，再销毁线程池（其析构会 join 所有 worker）
    std::vector<ConnPtr> remaining;
    {
        std::lock_guard<std::mutex> lock(conns_mutex_);
        for (auto& kv : conns_) remaining.push_back(kv.second);
    }
    for (const ConnPtr& conn : remaining) {
        std::lock_guard<std::mutex> lock(conn->mutex);
        close_connection(conn, "server shutdown");
    }
    if (pool_) pool_->stop();

    NOVA_LOG_INFO(nova::format("server stopped. total_requests=%llu",
                               static_cast<unsigned long long>(
                                   total_requests_.load(std::memory_order_relaxed))));
}

}  // namespace nova
