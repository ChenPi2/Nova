#include "middlewares.h"

#include <chrono>

#include "../common/gzip.h"
#include "../common/logger.h"
#include "../common/util.h"
#include "../http/http_response.h"

namespace nova {

Middleware make_logger_middleware() {
    return [](Context& ctx, Next next) {
        auto start = std::chrono::steady_clock::now();
        next();
        auto cost_us = std::chrono::duration_cast<std::chrono::microseconds>(
                           std::chrono::steady_clock::now() - start)
                           .count();
        NOVA_LOG_INFO(nova::format("%s %s -> %d  %.2fms  %zuB  ip=%s", ctx.req().method_raw.c_str(),
                                   ctx.req().path.c_str(), ctx.res().status,
                                   static_cast<double>(cost_us) / 1000.0, ctx.res().body.size(),
                                   ctx.client_ip().c_str()));
    };
}

Middleware make_recovery_middleware() {
    return [](Context& ctx, Next next) {
        try {
            next();
        } catch (const std::exception& e) {
            NOVA_LOG_ERROR(std::string("handler exception: ") + e.what());
            ctx.res().reset();
            ctx.json_error(500, "internal server error");
            ctx.abort();
        } catch (...) {
            NOVA_LOG_ERROR("handler threw unknown exception");
            ctx.res().reset();
            ctx.json_error(500, "internal server error");
            ctx.abort();
        }
    };
}

Middleware make_cors_middleware(std::string allow_origin) {
    return [allow_origin = std::move(allow_origin)](Context& ctx, Next next) {
        if (ctx.req().method == Method::kOptions &&
            ctx.req().find("access-control-request-method") != nullptr) {
            ctx.res().status = 204;
            ctx.res().set("Access-Control-Allow-Origin", allow_origin);
            ctx.res().set("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, PATCH, OPTIONS");
            ctx.res().set("Access-Control-Allow-Headers", "Content-Type, Authorization");
            ctx.res().set("Access-Control-Max-Age", "86400");
            ctx.res().set_content_length(0);
            ctx.abort();
            return;
        }
        next();
        ctx.res().set("Access-Control-Allow-Origin", allow_origin);
        ctx.res().set("Access-Control-Expose-Headers", "ETag, Content-Range, X-RateLimit-Remaining");
    };
}

Middleware make_compress_middleware(size_t min_size, int level) {
    return [min_size, level](Context& ctx, Next next) {
        next();
        if (ctx.aborted() || ctx.res().chunked || ctx.res().head_only) return;
        if (ctx.res().body.size() < min_size) return;
        if (!gzip_available()) return;

        const std::string* accept = ctx.req().find("accept-encoding");
        if (accept == nullptr || !contains_ci(*accept, "gzip")) return;

        std::string type = ctx.res().get("Content-Type");
        if (!is_compressible_type(type)) return;

        std::string compressed = gzip_compress(ctx.res().body, level);
        if (compressed.empty() || compressed.size() >= ctx.res().body.size()) return;

        ctx.res().body = std::move(compressed);
        ctx.res().set("Content-Encoding", "gzip");
        // Vary 让中间缓存知道"压缩结果依赖 Accept-Encoding"
        ctx.res().set("Vary", "Accept-Encoding");
        ctx.res().set_content_length(ctx.res().body.size());
    };
}

Middleware make_rate_limit_middleware(std::shared_ptr<TokenBucketLimiter> limiter) {
    return [limiter](Context& ctx, Next next) {
        if (limiter == nullptr) {
            next();
            return;
        }
        // 先看 X-Forwarded-For（有反向代理时才是真实 IP），否则用对端地址
        std::string key = ctx.req().header("x-forwarded-for", ctx.client_ip());
        size_t comma = key.find(',');
        if (comma != std::string::npos) key = std::string(trim(key.substr(0, comma)));

        if (!limiter->allow(key)) {
            ctx.res().set("Retry-After", "1");
            ctx.res().set("X-RateLimit-Limit", std::to_string(static_cast<int>(limiter->rate())));
            ctx.json_error(429, "too many requests");
            ctx.abort();
            return;
        }
        next();
        ctx.res().set("X-RateLimit-Remaining",
                      std::to_string(static_cast<int>(limiter->remaining(key))));
    };
}

bool extract_bearer_token(const HttpRequest& req, std::string* token) {
    const std::string* auth = req.find("authorization");
    if (auth == nullptr) return false;
    std::string_view v = trim(*auth);
    // 大小写不敏感比较前缀（RFC 7235：scheme 不区分大小写）
    if (v.size() < 7 || to_lower(v.substr(0, 7)) != "bearer ") return false;
    std::string_view value = trim(v.substr(7));
    if (value.empty()) return false;
    if (token != nullptr) *token = std::string(value);
    return true;
}

Middleware make_auth_middleware(std::string secret) {
    return [secret = std::move(secret)](Context& ctx, Next next) {
        std::string token;
        if (!extract_bearer_token(ctx.req(), &token)) {
            ctx.res().set("WWW-Authenticate", "Bearer realm=\"nova\"");
            ctx.json_error(401, "missing bearer token");
            ctx.abort();
            return;
        }
        JwtClaims claims;
        std::string error;
        if (!Jwt::verify(token, secret, &claims, &error)) {
            NOVA_LOG_WARN(std::string("jwt verify failed: ") + error);
            ctx.res().set("WWW-Authenticate", "Bearer error=\"invalid_token\"");
            ctx.json_error(401, "invalid or expired token");
            ctx.abort();
            return;
        }
        ctx.state["user_id"] = claims.subject;
        ctx.state["jwt_exp"] = std::to_string(claims.expires_at);
        next();
    };
}

}  // namespace nova
