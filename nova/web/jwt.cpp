#include "jwt.h"

#include <chrono>
#include <vector>

#include "../common/util.h"

namespace nova {

long long Jwt::now_seconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

bool Jwt::constant_time_equal(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        diff = static_cast<unsigned char>(diff |
                                          (static_cast<unsigned char>(a[i]) ^ static_cast<unsigned char>(b[i])));
    }
    return diff == 0;
}

std::string Jwt::sign(const Json& payload, const std::string& secret) {
    static const std::string kHeaderJson = R"({"alg":"HS256","typ":"JWT"})";
    std::string header_b64 = base64url_encode(kHeaderJson);
    std::string payload_b64 = base64url_encode(payload.dump());
    std::string signing_input = header_b64 + "." + payload_b64;

    auto mac = hmac_sha256(secret, signing_input);
    std::string sig_b64 =
        base64url_encode(std::string_view(reinterpret_cast<const char*>(mac.data()), mac.size()));
    return signing_input + "." + sig_b64;
}

std::string Jwt::sign_simple(const std::string& subject, const std::string& secret,
                             long long ttl_seconds,
                             const std::map<std::string, std::string>& extra) {
    Json payload = Json::object();
    payload["sub"] = subject;
    payload["iat"] = now_seconds();
    payload["exp"] = now_seconds() + ttl_seconds;
    for (const auto& kv : extra) {
        payload[kv.first] = kv.second;
    }
    return sign(payload, secret);
}

bool Jwt::verify(const std::string& token, const std::string& secret, JwtClaims* claims,
                 std::string* error) {
    auto set_error = [error](const std::string& msg) {
        if (error != nullptr) *error = msg;
        return false;
    };

    std::vector<std::string_view> parts = split(token, '.');
    if (parts.size() != 3) return set_error("token must have 3 parts");

    std::string_view signing_input = std::string_view(token).substr(0, parts[0].size() + 1 + parts[1].size());

    auto expect_sig = hmac_sha256(secret, signing_input);
    std::string expect_b64 =
        base64url_encode(std::string_view(reinterpret_cast<const char*>(expect_sig.data()), expect_sig.size()));

    if (!constant_time_equal(expect_b64, parts[2])) return set_error("signature mismatch");

    auto header_raw = base64url_decode(parts[0]);
    if (!header_raw.has_value()) return set_error("bad header encoding");
    auto header_json = Json::parse(*header_raw);
    if (!header_json.has_value() || !header_json->is_object()) return set_error("bad header json");
    if (header_json->str_or("alg", "") != "HS256") return set_error("unsupported alg");

    auto payload_raw = base64url_decode(parts[1]);
    if (!payload_raw.has_value()) return set_error("bad payload encoding");
    auto payload_json = Json::parse(*payload_raw);
    if (!payload_json.has_value() || !payload_json->is_object()) return set_error("bad payload json");

    const Json& p = *payload_json;
    long long now = now_seconds();

    long long exp = p.int_or("exp", 0);
    if (exp != 0 && now >= exp) return set_error("token expired");

    long long nbf = p.int_or("nbf", 0);
    if (nbf != 0 && now < nbf) return set_error("token not active yet");

    if (claims != nullptr) {
        claims->payload = p;
        claims->subject = p.str_or("sub", "");
        claims->expires_at = exp;
        claims->issued_at = p.int_or("iat", 0);
        claims->not_before = nbf;
    }
    return true;
}

}  // namespace nova
