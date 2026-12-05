// nova/web/middlewares.h —— 内置中间件
#pragma once

#include <memory>
#include <string>

#include "context.h"
#include "jwt.h"
#include "token_bucket.h"

namespace nova {

// 访问日志：method path status 耗时 响应字节 客户端 IP
Middleware make_logger_middleware();

// 异常兜底：业务代码抛异常 → 500，不让工作线程死掉
Middleware make_recovery_middleware();

// CORS：OPTIONS 预检直接 204；其它响应补 Access-Control-* 头
Middleware make_cors_middleware(std::string allow_origin = "*");

// gzip 压缩（编译期没有 zlib 时自动不做任何事）
Middleware make_compress_middleware(size_t min_size = 1024, int level = 6);

// 令牌桶限流（按客户端 IP）
Middleware make_rate_limit_middleware(std::shared_ptr<TokenBucketLimiter> limiter);

// JWT 鉴权：要求 Authorization: Bearer <token>；成功后写入 ctx.state["user_id"]
Middleware make_auth_middleware(std::string secret);

// 从请求头里取 Bearer token
bool extract_bearer_token(const HttpRequest& req, std::string* token);

}  // namespace nova
