// nova/main.cpp —— 启动入口
// 用法：./nova_server -p 8080 -t 4 -r ./www --jwt-secret xxx
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#include "api/user_api.h"
#include "common/gzip.h"
#include "common/logger.h"
#include "db/user_store.h"
#include "web/server.h"

namespace {

void print_usage(const char* prog) {
    std::printf(
        "nova —— C++17 HTTP/1.1 server (epoll + thread pool + router + middleware + JWT)\n"
        "\n"
        "用法: %s [选项]\n"
        "  -p, --port <n>        监听端口（默认 8080）\n"
        "  -b, --bind <ip>       绑定地址（默认 0.0.0.0）\n"
        "  -t, --threads <n>     工作线程数（默认 CPU 核数，至少 1）\n"
        "  -r, --root <dir>      静态文件根目录（默认 ./www）\n"
        "      --jwt-secret <s>  JWT 签名密钥（默认 dev 用占位值）\n"
        "      --jwt-ttl <n>     JWT 有效期秒数（默认 3600）\n"
        "      --rate <n>        每 IP 每秒令牌数（默认 100）\n"
        "      --burst <n>       每 IP 突发上限（默认 200）\n"
        "      --redis <host:port>  使用 Redis 做缓存（需编译时检测到 hiredis）\n"
        "      --no-cors         关闭 CORS 中间件\n"
        "      --no-ratelimit    关闭全局限流\n"
        "      --log <level>     trace|debug|info|warn|error（默认 info）\n"
        "      --db-host <ip>    MySQL 地址（默认 127.0.0.1）\n"
        "      --db-port <n>     MySQL 端口（默认 3306）\n"
        "      --db-user <s>     MySQL 用户名（默认 nova）\n"
        "      --db-name <s>     库名（默认 nova）\n"
        "      --db-pass <s>     密码（优先读环境变量 NOVA_DB_PASS）\n"
        "      --db-pool <n>     连接池大小（默认 4）\n"
        "      --no-db           强制使用内存用户表，不连 MySQL\n"
        "  -h, --help            显示帮助\n",
        prog);
}

const char* next_arg(int argc, char** argv, int& i) { return (i + 1 < argc) ? argv[++i] : nullptr; }

nova::LogLevel parse_log_level(const std::string& s) {
    if (s == "trace") return nova::LogLevel::kTrace;
    if (s == "debug") return nova::LogLevel::kDebug;
    if (s == "warn") return nova::LogLevel::kWarn;
    if (s == "error") return nova::LogLevel::kError;
    return nova::LogLevel::kInfo;
}

}  // namespace

int main(int argc, char** argv) {
    nova::ServerConfig config;
    config.thread_num = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
    std::string log_level = "info";
    std::string redis_addr;
    nova::DbConfig db_config;
    const char* env_pass = std::getenv("NOVA_DB_PASS");
    if (env_pass != nullptr) db_config.password = env_pass;  // 密码不写死在代码里

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "-h" || a == "--help") {
            print_usage(argv[0]);
            return 0;
        }
        if (a == "-p" || a == "--port") {
            const char* v = next_arg(argc, argv, i);
            if (v == nullptr) {
                print_usage(argv[0]);
                return 1;
            }
            config.port = std::atoi(v);
        } else if (a == "-b" || a == "--bind") {
            const char* v = next_arg(argc, argv, i);
            if (v == nullptr) return 1;
            config.bind_addr = v;
        } else if (a == "-t" || a == "--threads") {
            const char* v = next_arg(argc, argv, i);
            if (v == nullptr) return 1;
            config.thread_num = std::max(1, std::atoi(v));
        } else if (a == "-r" || a == "--root") {
            const char* v = next_arg(argc, argv, i);
            if (v == nullptr) return 1;
            config.static_root = v;
        } else if (a == "--jwt-secret") {
            const char* v = next_arg(argc, argv, i);
            if (v == nullptr) return 1;
            config.jwt_secret = v;
        } else if (a == "--jwt-ttl") {
            const char* v = next_arg(argc, argv, i);
            if (v == nullptr) return 1;
            config.jwt_ttl_sec = std::atoi(v);
        } else if (a == "--rate") {
            const char* v = next_arg(argc, argv, i);
            if (v == nullptr) return 1;
            config.rate_limit_per_sec = std::atof(v);
        } else if (a == "--burst") {
            const char* v = next_arg(argc, argv, i);
            if (v == nullptr) return 1;
            config.rate_limit_burst = std::atof(v);
        } else if (a == "--redis") {
            const char* v = next_arg(argc, argv, i);
            if (v == nullptr) return 1;
            redis_addr = v;
        } else if (a == "--no-cors") {
            config.enable_cors = false;
        } else if (a == "--no-ratelimit") {
            config.enable_rate_limit = false;
        } else if (a == "--log") {
            const char* v = next_arg(argc, argv, i);
            if (v == nullptr) return 1;
            log_level = v;
        } else if (a == "--db-host") {
            const char* v = next_arg(argc, argv, i);
            if (v == nullptr) return 1;
            db_config.host = v;
        } else if (a == "--db-port") {
            const char* v = next_arg(argc, argv, i);
            if (v == nullptr) return 1;
            db_config.port = std::atoi(v);
        } else if (a == "--db-user") {
            const char* v = next_arg(argc, argv, i);
            if (v == nullptr) return 1;
            db_config.user = v;
        } else if (a == "--db-name") {
            const char* v = next_arg(argc, argv, i);
            if (v == nullptr) return 1;
            db_config.database = v;
        } else if (a == "--db-pass") {
            const char* v = next_arg(argc, argv, i);
            if (v == nullptr) return 1;
            db_config.password = v;
        } else if (a == "--db-pool") {
            const char* v = next_arg(argc, argv, i);
            if (v == nullptr) return 1;
            db_config.pool_size = std::max(1, std::atoi(v));
        } else if (a == "--no-db") {
            db_config.enabled = false;
        } else {
            std::fprintf(stderr, "unknown option: %s\n", a.c_str());
            print_usage(argv[0]);
            return 1;
        }
    }

    nova::Logger::instance().set_level(parse_log_level(log_level));
    if (config.jwt_secret == "change-me-in-production") {
        NOVA_LOG_WARN("jwt secret is the default value —— 生产环境请用 --jwt-secret 指定");
    }

    nova::Server server(config);

#if defined(NOVA_WITH_REDIS)
    if (!redis_addr.empty()) {
        std::string host = redis_addr;
        int port = 6379;
        size_t colon = redis_addr.find(':');
        if (colon != std::string::npos) {
            host = redis_addr.substr(0, colon);
            port = std::atoi(redis_addr.substr(colon + 1).c_str());
        }
        server.set_cache(nova::Cache::create_redis(host, port));
        NOVA_LOG_INFO("cache backend: " + std::string(server.cache()->name()));
    }
#else
    if (!redis_addr.empty()) {
        NOVA_LOG_WARN("--redis 忽略：编译时未检测到 hiredis（apt install libhiredis-dev 后重新 cmake）");
    }
#endif

    // 用户存储：检测到 mysqlclient 且连通则走 MySQL 连接池，否则自动降级为内存表
    auto user_store = nova::create_user_store(db_config);

    // RESTful 用户接口
    auto user_api = std::make_shared<nova::UserApi>(server.cache(), config.jwt_secret,
                                                    config.jwt_ttl_sec, user_store);
    user_api->register_routes(server.router());

    // 健康检查（不需要鉴权）
    server.router().get("/api/v1/health", [](nova::Context& ctx) {
        nova::Json j = nova::Json::object();
        j["status"] = "ok";
        j["server"] = "nova/2.0";
        ctx.json(200, j);
    });

    // 运行指标（面试可讲：可观测性）
    const auto started_at = std::chrono::steady_clock::now();
    server.router().get("/api/v1/stats", [&server, started_at, user_store](nova::Context& ctx) {
        auto uptime = std::chrono::duration_cast<std::chrono::seconds>(
                          std::chrono::steady_clock::now() - started_at)
                          .count();
        nova::Json j = nova::Json::object();
        j["uptime_seconds"] = static_cast<long long>(uptime);
        j["total_requests"] = static_cast<long long>(server.total_requests());
        j["active_connections"] = static_cast<long long>(server.active_connections());
        j["cache"] = server.cache() ? server.cache()->name() : "none";
        j["gzip"] = nova::gzip_available();
        j["db"] = user_store->name();
        ctx.json(200, j);
    });

    if (!server.init()) {
        NOVA_LOG_ERROR("server init failed");
        return 1;
    }
    server.run();
    return 0;
}
