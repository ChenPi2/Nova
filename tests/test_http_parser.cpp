// tests/test_http_parser.cpp —— HTTP/1.1 解析器测试
#include <gtest/gtest.h>

#include "../nova/http/http_request.h"

using namespace nova;

namespace {

bool feed(HttpParser& parser, Buffer& buf, const std::string& raw) {
    buf.append(raw);
    return parser.parse(buf) == HttpParser::Status::kComplete;
}

}  // namespace

TEST(HttpParser, SimpleGet) {
    HttpParser parser;
    Buffer buf;
    const std::string raw =
        "GET /index.html?a=1&b=hello%20world HTTP/1.1\r\n"
        "Host: localhost:8080\r\n"
        "User-Agent: curl/8.0\r\n"
        "Accept: */*\r\n"
        "\r\n";
    ASSERT_TRUE(feed(parser, buf, raw));

    const HttpRequest& req = parser.request();
    EXPECT_EQ(req.method, Method::kGet);
    EXPECT_EQ(req.path, "/index.html");
    EXPECT_EQ(req.version, "HTTP/1.1");
    EXPECT_EQ(req.query_string, "a=1&b=hello%20world");
    EXPECT_EQ(req.query("a"), "1");
    EXPECT_EQ(req.query("b"), "hello world");
    EXPECT_EQ(req.header("host"), "localhost:8080");
    EXPECT_TRUE(req.keep_alive);
    EXPECT_TRUE(req.body.empty());
}

TEST(HttpParser, SplitAcrossPackets) {
    HttpParser parser;
    Buffer buf;
    // 逐字节喂，模拟 TCP 拆包
    const std::string raw =
        "POST /api/v1/users HTTP/1.1\r\nHost: x\r\nContent-Length: 5\r\n\r\nhello";
    for (size_t i = 0; i + 1 < raw.size(); ++i) {
        buf.append(raw.substr(i, 1));
        EXPECT_EQ(parser.parse(buf), HttpParser::Status::kIncomplete);
    }
    buf.append(raw.substr(raw.size() - 1));
    EXPECT_EQ(parser.parse(buf), HttpParser::Status::kComplete);
    EXPECT_EQ(parser.request().body, "hello");
    EXPECT_EQ(parser.request().method, Method::kPost);
}

TEST(HttpParser, ConnectionClose) {
    HttpParser parser;
    Buffer buf;
    ASSERT_TRUE(feed(parser, buf,
                     "GET / HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n"));
    EXPECT_FALSE(parser.request().keep_alive);
}

TEST(HttpParser, Http10DefaultsToClose) {
    HttpParser parser;
    Buffer buf;
    ASSERT_TRUE(feed(parser, buf, "GET / HTTP/1.0\r\nHost: x\r\n\r\n"));
    EXPECT_FALSE(parser.request().keep_alive);

    HttpParser parser2;
    Buffer buf2;
    ASSERT_TRUE(feed(parser2, buf2,
                     "GET / HTTP/1.0\r\nHost: x\r\nConnection: keep-alive\r\n\r\n"));
    EXPECT_TRUE(parser2.request().keep_alive);
}

TEST(HttpParser, ChunkedBody) {
    HttpParser parser;
    Buffer buf;
    const std::string raw =
        "POST /upload HTTP/1.1\r\n"
        "Host: x\r\n"
        "Transfer-Encoding: chunked\r\n"
        "\r\n"
        "5\r\nhello\r\n"
        "6\r\n world\r\n"
        "0\r\n\r\n";
    ASSERT_TRUE(feed(parser, buf, raw));
    EXPECT_TRUE(parser.request().chunked);
    EXPECT_EQ(parser.request().body, "hello world");
}

TEST(HttpParser, ChunkedBodySplit) {
    HttpParser parser;
    Buffer buf;
    buf.append("POST / HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n4\r\nab");
    EXPECT_EQ(parser.parse(buf), HttpParser::Status::kIncomplete);
    buf.append("cd\r\n0\r\n\r\n");
    EXPECT_EQ(parser.parse(buf), HttpParser::Status::kComplete);
    EXPECT_EQ(parser.request().body, "abcd");
}

TEST(HttpParser, PipelinedRequests) {
    HttpParser parser;
    Buffer buf;
    buf.append("GET /a HTTP/1.1\r\nHost: x\r\n\r\nGET /b HTTP/1.1\r\nHost: x\r\n\r\n");
    ASSERT_EQ(parser.parse(buf), HttpParser::Status::kComplete);
    EXPECT_EQ(parser.request().path, "/a");

    parser.reset();
    ASSERT_EQ(parser.parse(buf), HttpParser::Status::kComplete);
    EXPECT_EQ(parser.request().path, "/b");
    EXPECT_EQ(buf.readable(), 0u);
}

TEST(HttpParser, BadRequests) {
    {
        HttpParser parser;
        Buffer buf;
        buf.append("GET  HTTP/1.1\r\nHost: x\r\n\r\n");
        EXPECT_EQ(parser.parse(buf), HttpParser::Status::kError);
        EXPECT_EQ(parser.error_status(), 400);
    }
    {
        HttpParser parser;
        Buffer buf;
        // HTTP/1.1 缺 Host
        buf.append("GET / HTTP/1.1\r\nUser-Agent: x\r\n\r\n");
        EXPECT_EQ(parser.parse(buf), HttpParser::Status::kError);
        EXPECT_EQ(parser.error_status(), 400);
    }
    {
        HttpParser parser;
        Buffer buf;
        buf.append("GET / HTTP/9.9\r\nHost: x\r\n\r\n");
        EXPECT_EQ(parser.parse(buf), HttpParser::Status::kError);
        EXPECT_EQ(parser.error_status(), 505);
    }
    {
        HttpParser parser;
        Buffer buf;
        buf.append("POST / HTTP/1.1\r\nHost: x\r\nContent-Length: abc\r\n\r\n");
        EXPECT_EQ(parser.parse(buf), HttpParser::Status::kError);
        EXPECT_EQ(parser.error_status(), 400);
    }
}

TEST(HttpParser, BodyTooLarge) {
    HttpParser parser(1024);  // max_body = 1KB
    Buffer buf;
    buf.append("POST / HTTP/1.1\r\nHost: x\r\nContent-Length: 4096\r\n\r\n");
    EXPECT_EQ(parser.parse(buf), HttpParser::Status::kError);
    EXPECT_EQ(parser.error_status(), 413);
}

TEST(HttpParser, Cookies) {
    HttpParser parser;
    Buffer buf;
    ASSERT_TRUE(feed(parser, buf,
                     "GET / HTTP/1.1\r\nHost: x\r\nCookie: a=1; b=two; token=abc.def\r\n\r\n"));
    EXPECT_EQ(parser.request().cookie("a"), "1");
    EXPECT_EQ(parser.request().cookie("b"), "two");
    EXPECT_EQ(parser.request().cookie("token"), "abc.def");
    EXPECT_EQ(parser.request().cookie("missing", "d"), "d");
}

TEST(HttpParser, LargeBodyAcrossManyReads) {
    HttpParser parser;
    Buffer buf;
    const std::string payload(100000, 'z');
    buf.append("POST / HTTP/1.1\r\nHost: x\r\nContent-Length: " +
               std::to_string(payload.size()) + "\r\n\r\n");
    size_t sent = 0;
    bool completed = false;
    while (sent < payload.size()) {
        size_t chunk = std::min<size_t>(8192, payload.size() - sent);
        buf.append(payload.substr(sent, chunk));
        sent += chunk;
        auto st = parser.parse(buf);
        if (st == HttpParser::Status::kComplete) {
            completed = true;
            break;
        }
        ASSERT_EQ(st, HttpParser::Status::kIncomplete);
    }
    ASSERT_TRUE(completed);
    EXPECT_EQ(parser.request().body.size(), payload.size());
    EXPECT_EQ(parser.request().body, payload);
}
