// nova/web/jwt.h —— HS256 JWT，不依赖 OpenSSL
// 组成：base64url(header) "." base64url(payload) "." base64url(HMAC-SHA256(前两段, secret))
// exp 由服务端校验，签名校验失败一律视为无效 token。
#pragma once

#include <map>
#include <string>
#include <string_view>

#include "../common/json.h"

namespace nova {

struct JwtClaims {
    Json payload;
    std::string subject;
    long long expires_at = 0;
    long long issued_at = 0;
    long long not_before = 0;
};

class Jwt {
public:
    static long long now_seconds();

    // 用 HS256 签发
    static std::string sign(const Json& payload, const std::string& secret);

    // 便捷签发：自动填 sub / iat / exp
    static std::string sign_simple(const std::string& subject, const std::string& secret,
                                   long long ttl_seconds,
                                   const std::map<std::string, std::string>& extra = {});

    // 校验签名与时间。失败时 error 写原因，失败原因不要回显给客户端（防信息泄露）
    static bool verify(const std::string& token, const std::string& secret, JwtClaims* claims,
                       std::string* error);

    static bool constant_time_equal(std::string_view a, std::string_view b);
};

}  // namespace nova
