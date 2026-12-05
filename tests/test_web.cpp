// tests/test_web.cpp —— 路由 / 中间件 / JWT / 限流 / 响应构造 测试
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <string>
#include <thread>

#include "../nova/http/http_request.h"
#include "../nova/http/http_response.h"
#include "../nova/web/jwt.h"
#include "../nova/web/middlewares.h"
#include "../nova/web/router.h"
#include "../nova/web/token_bucket.h"

using namespace nova;

namespace {

// 用解析器造一个真实请求，避免手写 HttpRequest 结构
HttpRequest make_request(const std::string& raw) {
    static HttpParser parser;  // 单线程测试，复用即可
    Buffer buf;
    parser.reset();
    buf.append(raw);
    EXPECT_EQ(parser.parse(buf), HttpParser::Status::kComplete);
    return parser.request();
}

struct Exchange {
    std::string raw_request;
    HttpRequest req;
    HttpResponse res;

    explicit Exchange(const std::string& raw) : raw_request(raw), req(make_request(raw)) {}
    Context context() { return Context(req, res, "127.0.0.1"); }
};

}  // namespace

TEST(Router, MatchStaticAndParams) {
    Router router;
    router.get("/api/v1/users", [](Context& ctx) { ctx.json(200, Json::array()); });
    router.get("/api/v1/users/:id", [](Context& ctx) {
        Json j = Json::object();
        j["id"] = ctx.param("id");
        ctx.json(200, j);
    });

    Exchange ex("GET /api/v1/users/42 HTTP/1.1\r\nHost: x\r\n\r\n");
    Context ctx = ex.context();
    ASSERT_TRUE(router.handle(ctx));
    EXPECT_EQ(ex.res.status, 200);
    EXPECT_EQ(ex.res.body, R"({"id":"42"})");
}

TEST(Router, NoMatchReturnsFalse) {
    Router router;
    router.get("/only", [](Context&) {});
    Exchange ex("GET /nope HTTP/1.1\r\nHost: x\r\n\r\n");
    Context ctx = ex.context();
    EXPECT_FALSE(router.handle(ctx));
}

TEST(Router, MethodNotAllowed) {
    Router router;
    router.get("/resource", [](Context&) {});
    Exchange ex("POST /resource HTTP/1.1\r\nHost: x\r\nContent-Length: 0\r\n\r\n");
    Context ctx = ex.context();
    ASSERT_TRUE(router.handle(ctx));
    EXPECT_EQ(ex.res.status, 405);
    EXPECT_EQ(ex.res.get("Allow"), "GET");
}

TEST(Router, Wildcard) {
    Router router;
    router.get("/static/*", [](Context& ctx) {
        ctx.text(200, ctx.param("wildcard"));
    });
    Exchange ex("GET /static/css/site.css HTTP/1.1\r\nHost: x\r\n\r\n");
    Context ctx = ex.context();
    ASSERT_TRUE(router.handle(ctx));
    EXPECT_EQ(ex.res.body, "css/site.css");
}

TEST(Router, MiddlewareOrderIsOnion) {
    Router router;
    std::string trace;
    router.use([&trace](Context&, Next next) {
        trace += "A1";
        next();
        trace += "A2";
    });
    router.get("/x", [&trace](Context&) { trace += "H"; },
               {[&trace](Context&, Next next) {
                   trace += "R1";
                   next();
                   trace += "R2";
               }});

    Exchange ex("GET /x HTTP/1.1\r\nHost: x\r\n\r\n");
    Context ctx = ex.context();
    ASSERT_TRUE(router.handle(ctx));
    EXPECT_EQ(trace, "A1R1HR2A2");
}

TEST(Jwt, SignAndVerify) {
    const std::string secret = "s3cr3t";
    std::string token = Jwt::sign_simple("42", secret, 3600, {{"name", "alice"}});

    // 结构：三段，用 '.' 分隔
    EXPECT_EQ(std::count(token.begin(), token.end(), '.'), 2);

    JwtClaims claims;
    std::string error;
    ASSERT_TRUE(Jwt::verify(token, secret, &claims, &error)) << error;
    EXPECT_EQ(claims.subject, "42");
    EXPECT_EQ(claims.payload.str_or("name", ""), "alice");
    EXPECT_GT(claims.expires_at, Jwt::now_seconds());
}

TEST(Jwt, RejectsTamperedPayload) {
    const std::string secret = "s3cr3t";
    std::string token = Jwt::sign_simple("42", secret, 3600);

    // 篡改 payload 段的一个字符
    size_t first_dot = token.find('.');
    size_t second_dot = token.find('.', first_dot + 1);
    ASSERT_NE(second_dot, std::string::npos);
    token[first_dot + 2] = (token[first_dot + 2] == 'A') ? 'B' : 'A';

    JwtClaims claims;
    std::string error;
    EXPECT_FALSE(Jwt::verify(token, secret, &claims, &error));
}

TEST(Jwt, RejectsWrongSecretAndExpired) {
    std::string token = Jwt::sign_simple("42", "secret-a", 3600);
    JwtClaims claims;
    std::string error;
    EXPECT_FALSE(Jwt::verify(token, "secret-b", &claims, &error));

    std::string expired = Jwt::sign_simple("42", "secret-a", -10);
    EXPECT_FALSE(Jwt::verify(expired, "secret-a", &claims, &error));
    EXPECT_EQ(error, "token expired");

    EXPECT_FALSE(Jwt::verify("not.a.token", "secret-a", &claims, &error));
}

TEST(Jwt, ConstantTimeEqual) {
    EXPECT_TRUE(Jwt::constant_time_equal("abc", "abc"));
    EXPECT_FALSE(Jwt::constant_time_equal("abc", "abd"));
    EXPECT_FALSE(Jwt::constant_time_equal("abc", "abcd"));
}

TEST(TokenBucket, RefillAndBurst) {
    TokenBucketLimiter limiter(10.0, 5.0);  // 10/s，突发 5
    for (int i = 0; i < 5; ++i) {
        EXPECT_TRUE(limiter.allow("1.1.1.1")) << "burst #" << i;
    }
    EXPECT_FALSE(limiter.allow("1.1.1.1"));       // 桶空了
    EXPECT_TRUE(limiter.allow("2.2.2.2"));        // 别的 key 不受影响
    EXPECT_EQ(limiter.key_count(), 2u);
}

TEST(TokenBucket, RecoversOverTime) {
    TokenBucketLimiter limiter(1000.0, 1.0);  // 1000/s，突发 1
    EXPECT_TRUE(limiter.allow("k"));
    EXPECT_FALSE(limiter.allow("k"));
    std::this_thread::sleep_for(std::chrono::milliseconds(5));  // 补 ~5 个令牌
    EXPECT_TRUE(limiter.allow("k"));
}

TEST(AuthMiddleware, MissingAndInvalidToken) {
    Exchange ex("GET /me HTTP/1.1\r\nHost: x\r\n\r\n");
    Context ctx = ex.context();
    auto mw = make_auth_middleware("secret");
    bool handler_called = false;
    mw(ctx, [&handler_called] { handler_called = true; });
    EXPECT_FALSE(handler_called);
    EXPECT_EQ(ex.res.status, 401);

    Exchange ex2("GET /me HTTP/1.1\r\nHost: x\r\nAuthorization: Bearer bad.token.here\r\n\r\n");
    Context ctx2 = ex2.context();
    mw(ctx2, [&handler_called] { handler_called = true; });
    EXPECT_FALSE(handler_called);
    EXPECT_EQ(ex2.res.status, 401);
}

TEST(AuthMiddleware, ValidTokenPopulatesState) {
    const std::string secret = "secret";
    std::string token = Jwt::sign_simple("7", secret, 60);
    Exchange ex("GET /me HTTP/1.1\r\nHost: x\r\nAuthorization: Bearer " + token + "\r\n\r\n");
    Context ctx = ex.context();
    auto mw = make_auth_middleware(secret);
    bool called = false;
    mw(ctx, [&called] { called = true; });
    EXPECT_TRUE(called);
    EXPECT_EQ(ctx.state["user_id"], "7");
}

TEST(RateLimitMiddleware, RejectsWhenExhausted) {
    auto limiter = std::make_shared<TokenBucketLimiter>(1.0, 2.0);
    auto mw = make_rate_limit_middleware(limiter);

    int allowed = 0;
    for (int i = 0; i < 5; ++i) {
        Exchange e("GET /x HTTP/1.1\r\nHost: x\r\n\r\n");
        Context c = e.context();
        bool called = false;
        mw(c, [&called] { called = true; });
        if (called) ++allowed;
    }
    EXPECT_EQ(allowed, 2);
}

TEST(HttpResponse, HeadAndChunk) {
    HttpResponse res;
    res.status = 200;
    res.set_content_type("text/plain; charset=utf-8");
    res.body = "hello";
    res.set_content_length(res.body.size());

    std::string head = build_response_head(res, true);
    EXPECT_TRUE(head.find("HTTP/1.1 200 OK\r\n") == 0);
    EXPECT_NE(head.find("Content-Type: text/plain; charset=utf-8\r\n"), std::string::npos);
    EXPECT_NE(head.find("Content-Length: 5\r\n"), std::string::npos);
    EXPECT_NE(head.find("Connection: keep-alive\r\n"), std::string::npos);
    EXPECT_NE(head.find("Server: nova/2.0\r\n"), std::string::npos);

    std::string closed = build_response_head(res, false);
    EXPECT_NE(closed.find("Connection: close\r\n"), std::string::npos);

    EXPECT_EQ(chunk_encode("hello"), "5\r\nhello\r\n");
    EXPECT_EQ(std::string(chunk_end()), "0\r\n\r\n");
    EXPECT_EQ(status_text(206), std::string("Partial Content"));
    EXPECT_EQ(status_text(429), std::string("Too Many Requests"));
}
