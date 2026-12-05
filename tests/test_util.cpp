// tests/test_util.cpp —— 基础工具测试（SHA-256 / HMAC / Base64URL / HTTP 日期 / URL 解码）
#include <gtest/gtest.h>

#include "../nova/common/json.h"
#include "../nova/common/util.h"

using namespace nova;

TEST(Sha256, KnownVectors) {
    EXPECT_EQ(sha256_hex(""),
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    EXPECT_EQ(sha256_hex("abc"),
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    // FIPS 180-2 测试向量 2：56 字节，跨块 + 需要额外补一块（覆盖 padding 边界）
    EXPECT_EQ(sha256_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

TEST(HmacSha256, Rfc4231Case2) {
    // RFC 4231 Test Case 2
    EXPECT_EQ(hmac_sha256_hex("Jefe", "what do ya want for nothing?"),
              "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
}

TEST(Base64Url, EncodeDecode) {
    EXPECT_EQ(base64url_encode("hello"), "aGVsbG8");
    // JWT 固定 header 的编码结果
    EXPECT_EQ(base64url_encode(R"({"alg":"HS256","typ":"JWT"})"),
              "eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9");

    for (const std::string& s : {std::string(""), std::string("a"), std::string("ab"),
                                 std::string("abc"), std::string("hello world"),
                                 std::string(1000, 'x')}) {
        auto back = base64url_decode(base64url_encode(s));
        ASSERT_TRUE(back.has_value());
        EXPECT_EQ(*back, s);
    }
    EXPECT_FALSE(base64url_decode("****").has_value());
}

TEST(UrlCodec, Decode) {
    EXPECT_EQ(url_decode("a%20b+c"), "a b c");
    EXPECT_EQ(url_decode("%E4%BD%A0%E5%A5%BD"), "你好");
    EXPECT_EQ(url_decode("no-escape"), "no-escape");
    EXPECT_EQ(url_encode("a b"), "a%20b");
}

TEST(HttpDate, RoundTripAndEpoch) {
    EXPECT_EQ(http_date_from_time_t(0), "Thu, 01 Jan 1970 00:00:00 GMT");
    EXPECT_EQ(parse_http_date("Thu, 01 Jan 1970 00:00:00 GMT").value_or(-1), 0);
    EXPECT_EQ(parse_http_date("Fri, 02 Jan 1970 00:00:00 GMT").value_or(-1), 86400);

    const std::string sample = "Sun, 06 Nov 1994 08:49:37 GMT";
    auto parsed = parse_http_date(sample);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(http_date_from_time_t(*parsed), sample);

    // 闰年 / 跨世纪
    EXPECT_EQ(http_date_from_time_t(parse_http_date("Mon, 01 Mar 2004 00:00:00 GMT").value_or(0)),
              "Mon, 01 Mar 2004 00:00:00 GMT");
    EXPECT_FALSE(parse_http_date("garbage").has_value());
}

TEST(Json, ParseAndDump) {
    auto j = Json::parse(R"({"name":"nova","n":42,"ok":true,"arr":[1,2,3],"f":1.5,"z":null})");
    ASSERT_TRUE(j.has_value());
    EXPECT_EQ(j->str_or("name", ""), "nova");
    EXPECT_EQ(j->int_or("n", 0), 42);
    EXPECT_TRUE(j->at("ok").as_bool());
    EXPECT_EQ(j->at("arr").size(), 3u);
    EXPECT_TRUE(j->at("z").is_null());

    // 转义：中文 + 引号 + 换行
    Json o = Json::object();
    o["text"] = std::string("你好 \"nova\"\n");
    std::string dumped = o.dump();
    auto again = Json::parse(dumped);
    ASSERT_TRUE(again.has_value());
    EXPECT_EQ(again->str_or("text", ""), "你好 \"nova\"\n");

    EXPECT_FALSE(Json::parse("{invalid}").has_value());
    EXPECT_FALSE(Json::parse("").has_value());
    EXPECT_FALSE(Json::parse("{} trailing").has_value());
}

TEST(Json, NestedAndArray) {
    auto j = Json::parse(R"({"items":[{"id":1},{"id":2}]})");
    ASSERT_TRUE(j.has_value());
    const Json& items = j->at("items");
    ASSERT_EQ(items.size(), 2u);
    EXPECT_EQ(items.items()[0].int_or("id", 0), 1);
    EXPECT_EQ(items.items()[1].int_or("id", 0), 2);
}

TEST(StringUtil, Basics) {
    EXPECT_EQ(to_lower("AbC"), "abc");
    EXPECT_EQ(trim("  hi \r\n"), "hi");
    EXPECT_TRUE(starts_with("hello", "he"));
    EXPECT_TRUE(ends_with("hello", "lo"));
    EXPECT_TRUE(contains_ci("Accept-Encoding: GZIP", "gzip"));
    auto parts = split("a,b,,c", ',');
    EXPECT_EQ(parts.size(), 4u);
    EXPECT_EQ(parts[2], "");
}
