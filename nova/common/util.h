// nova/common/util.h —— 基础工具（header-only）
// 包含：字符串处理、URL 编解码、Base64URL、SHA-256、HMAC-SHA256、HTTP 日期
#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nova {

// printf 风格的字符串拼装（只用于 POD 参数，避免引入 fmt 依赖）
template <typename... Args>
inline std::string format(const char* fmt, Args... args) {
    int n = std::snprintf(nullptr, 0, fmt, args...);
    if (n <= 0) return std::string();
    std::string s(static_cast<size_t>(n) + 1, '\0');
    std::snprintf(&s[0], s.size(), fmt, args...);
    s.resize(static_cast<size_t>(n));
    return s;
}

}  // namespace nova

namespace nova {

// ---------------------------------------------------------------------------
// 字符串
// ---------------------------------------------------------------------------

inline std::string to_lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

inline std::string to_upper(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    return out;
}

inline bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

inline std::string_view trim(std::string_view s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && is_space(s[b])) ++b;
    while (e > b && is_space(s[e - 1])) --e;
    return s.substr(b, e - b);
}

inline std::vector<std::string_view> split(std::string_view s, char delim) {
    std::vector<std::string_view> out;
    size_t start = 0;
    while (true) {
        size_t pos = s.find(delim, start);
        if (pos == std::string_view::npos) {
            out.push_back(s.substr(start));
            break;
        }
        out.push_back(s.substr(start, pos - start));
        start = pos + 1;
    }
    return out;
}

inline bool starts_with(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

inline bool ends_with(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() &&
           s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

inline bool contains_ci(std::string_view haystack, std::string_view needle) {
    return to_lower(haystack).find(to_lower(needle)) != std::string::npos;
}

inline int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// ---------------------------------------------------------------------------
// URL 编码 / 解码
// ---------------------------------------------------------------------------

inline std::string url_decode(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        char c = in[i];
        if (c == '+') {
            out.push_back(' ');
        } else if (c == '%' && i + 2 < in.size()) {
            int hi = hex_value(in[i + 1]);
            int lo = hex_value(in[i + 2]);
            if (hi < 0 || lo < 0) {
                out.push_back(c);
            } else {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
            }
        } else {
            out.push_back(c);
        }
    }
    return out;
}

inline std::string url_encode(std::string_view in) {
    static const char* kHex = "0123456789ABCDEF";
    std::string out;
    out.reserve(in.size() * 3);
    for (unsigned char c : in) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0x0f]);
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// JSON 字符串转义（供 json.h 与响应拼装使用）
// ---------------------------------------------------------------------------

inline std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// Base64URL（RFC 4648 §5，JWT 用；无 padding）
// ---------------------------------------------------------------------------

namespace detail {
inline const char* b64url_alphabet() {
    return "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
}
}  // namespace detail

inline std::string base64url_encode(std::string_view in) {
    const char* tbl = detail::b64url_alphabet();
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    size_t i = 0;
    while (i + 2 < in.size()) {
        uint32_t n = (static_cast<uint32_t>(static_cast<unsigned char>(in[i])) << 16) |
                     (static_cast<uint32_t>(static_cast<unsigned char>(in[i + 1])) << 8) |
                     static_cast<uint32_t>(static_cast<unsigned char>(in[i + 2]));
        out.push_back(tbl[(n >> 18) & 0x3f]);
        out.push_back(tbl[(n >> 12) & 0x3f]);
        out.push_back(tbl[(n >> 6) & 0x3f]);
        out.push_back(tbl[n & 0x3f]);
        i += 3;
    }
    size_t rest = in.size() - i;
    if (rest == 1) {
        uint32_t n = static_cast<uint32_t>(static_cast<unsigned char>(in[i])) << 16;
        out.push_back(tbl[(n >> 18) & 0x3f]);
        out.push_back(tbl[(n >> 12) & 0x3f]);
    } else if (rest == 2) {
        uint32_t n = (static_cast<uint32_t>(static_cast<unsigned char>(in[i])) << 16) |
                     (static_cast<uint32_t>(static_cast<unsigned char>(in[i + 1])) << 8);
        out.push_back(tbl[(n >> 18) & 0x3f]);
        out.push_back(tbl[(n >> 12) & 0x3f]);
        out.push_back(tbl[(n >> 6) & 0x3f]);
    }
    return out;
}

inline std::optional<std::string> base64url_decode(std::string_view in) {
    auto value_of = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '-') return 62;
        if (c == '_') return 63;
        return -1;
    };
    std::string out;
    out.reserve(in.size() * 3 / 4 + 3);
    uint32_t buffer = 0;
    int bits = 0;
    for (char c : in) {
        if (c == '=' || c == '\n' || c == '\r') continue;
        int v = value_of(c);
        if (v < 0) return std::nullopt;
        buffer = (buffer << 6) | static_cast<uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((buffer >> bits) & 0xff));
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// SHA-256（FIPS 180-4 实现，无第三方依赖）
// ---------------------------------------------------------------------------

class Sha256 {
public:
    Sha256() { reset(); }

    void reset() {
        h_ = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
              0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
        total_ = 0;
        buf_len_ = 0;
    }

    void update(const void* data, size_t len) {
        const uint8_t* p = static_cast<const uint8_t*>(data);
        total_ += len;
        while (len > 0) {
            size_t take = std::min(len, kBlock - buf_len_);
            std::memcpy(buf_ + buf_len_, p, take);
            buf_len_ += take;
            p += take;
            len -= take;
            if (buf_len_ == kBlock) {
                process(buf_);
                buf_len_ = 0;
            }
        }
    }

    void update(std::string_view s) { update(s.data(), s.size()); }

    // 返回 32 字节原始摘要
    std::array<uint8_t, 32> digest() {
        uint64_t bit_len = total_ * 8;
        buf_[buf_len_++] = 0x80;
        if (buf_len_ > 56) {
            while (buf_len_ < kBlock) buf_[buf_len_++] = 0;
            process(buf_);
            buf_len_ = 0;
        }
        while (buf_len_ < 56) buf_[buf_len_++] = 0;
        for (int i = 7; i >= 0; --i) {
            buf_[buf_len_++] = static_cast<uint8_t>((bit_len >> (i * 8)) & 0xff);
        }
        process(buf_);
        buf_len_ = 0;

        std::array<uint8_t, 32> out{};
        for (size_t i = 0; i < 8; ++i) {
            out[i * 4 + 0] = static_cast<uint8_t>((h_[i] >> 24) & 0xff);
            out[i * 4 + 1] = static_cast<uint8_t>((h_[i] >> 16) & 0xff);
            out[i * 4 + 2] = static_cast<uint8_t>((h_[i] >> 8) & 0xff);
            out[i * 4 + 3] = static_cast<uint8_t>(h_[i] & 0xff);
        }
        return out;
    }

private:
    static constexpr size_t kBlock = 64;

    static uint32_t rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }

    void process(const uint8_t* p) {
        static constexpr uint32_t k[64] = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
            0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
            0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
            0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
            0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
            0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
            0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
            0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
            0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
            0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
            0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(p[i * 4]) << 24) |
                   (static_cast<uint32_t>(p[i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(p[i * 4 + 2]) << 8) |
                   static_cast<uint32_t>(p[i * 4 + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }

        uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3];
        uint32_t e = h_[4], f = h_[5], g = h_[6], h = h_[7];

        for (int i = 0; i < 64; ++i) {
            uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            uint32_t ch = (e & f) ^ (~e & g);
            uint32_t t1 = h + s1 + ch + k[i] + w[i];
            uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = s0 + maj;
            h = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = b;
            b = a;
            a = t1 + t2;
        }

        h_[0] += a; h_[1] += b; h_[2] += c; h_[3] += d;
        h_[4] += e; h_[5] += f; h_[6] += g; h_[7] += h;
    }

    std::array<uint32_t, 8> h_{};
    uint8_t buf_[kBlock]{};
    size_t buf_len_ = 0;
    uint64_t total_ = 0;
};

inline std::string to_hex(const uint8_t* data, size_t len) {
    static const char* kHex = "0123456789abcdef";
    std::string out;
    out.resize(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out[i * 2] = kHex[data[i] >> 4];
        out[i * 2 + 1] = kHex[data[i] & 0x0f];
    }
    return out;
}

inline std::string sha256_hex(std::string_view data) {
    Sha256 s;
    s.update(data);
    auto d = s.digest();
    return to_hex(d.data(), d.size());
}

inline std::array<uint8_t, 32> sha256_raw(std::string_view data) {
    Sha256 s;
    s.update(data);
    return s.digest();
}

// HMAC-SHA256（RFC 2104）
inline std::array<uint8_t, 32> hmac_sha256(std::string_view key, std::string_view msg) {
    constexpr size_t kBlock = 64;
    std::array<uint8_t, kBlock> k{};
    if (key.size() > kBlock) {
        auto d = sha256_raw(key);
        std::memcpy(k.data(), d.data(), d.size());
    } else {
        std::memcpy(k.data(), key.data(), key.size());
    }

    std::array<uint8_t, kBlock> ipad{};
    std::array<uint8_t, kBlock> opad{};
    for (size_t i = 0; i < kBlock; ++i) {
        ipad[i] = static_cast<uint8_t>(k[i] ^ 0x36);
        opad[i] = static_cast<uint8_t>(k[i] ^ 0x5c);
    }

    Sha256 inner;
    inner.update(ipad.data(), ipad.size());
    inner.update(msg.data(), msg.size());
    auto inner_digest = inner.digest();

    Sha256 outer;
    outer.update(opad.data(), opad.size());
    outer.update(inner_digest.data(), inner_digest.size());
    return outer.digest();
}

inline std::string hmac_sha256_hex(std::string_view key, std::string_view msg) {
    auto d = hmac_sha256(key, msg);
    return to_hex(d.data(), d.size());
}

// 随机字节（读 /dev/urandom），用于 salt / session id
inline std::string random_bytes(size_t n) {
    std::string out(n, '\0');
    FILE* fp = std::fopen("/dev/urandom", "rb");
    if (fp == nullptr) {
        // 兜底：用时间 + 地址做伪随机，仅在 /dev/urandom 不可用时发生
        uint64_t seed = static_cast<uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        for (size_t i = 0; i < n; ++i) {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            out[i] = static_cast<char>((seed >> 33) & 0xff);
        }
        return out;
    }
    size_t got = std::fread(out.data(), 1, n, fp);
    std::fclose(fp);
    out.resize(got);
    return out;
}

inline std::string random_hex(size_t n_bytes) {
    std::string raw = random_bytes(n_bytes);
    return to_hex(reinterpret_cast<const uint8_t*>(raw.data()), raw.size());
}

// ---------------------------------------------------------------------------
// HTTP 日期（RFC 7231 IMF-fixdate: "Sun, 06 Nov 1994 08:49:37 GMT"）
// ---------------------------------------------------------------------------

namespace detail {
inline const char* const kWeekdays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
inline const char* const kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                      "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

// Howard Hinnant 的 days_from_civil：年/月/日 → 距 1970-01-01 的天数
inline int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2 ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}
}  // namespace detail

inline std::string http_date_from_time_t(int64_t epoch_sec) {
    int64_t days = epoch_sec / 86400;
    int64_t rem = epoch_sec % 86400;
    if (rem < 0) {
        rem += 86400;
        days -= 1;
    }
    int hour = static_cast<int>(rem / 3600);
    int minute = static_cast<int>((rem % 3600) / 60);
    int second = static_cast<int>(rem % 60);

    // civil_from_days
    int64_t z = days + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = static_cast<int64_t>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp + (mp < 10 ? 3 : -9);
    y += (m <= 2 ? 1 : 0);

    int weekday = static_cast<int>((days % 7 + 11) % 7);  // 1970-01-01 是周四

    char buf[64];
    std::snprintf(buf, sizeof(buf), "%s, %02u %s %04lld %02d:%02d:%02d GMT",
                  detail::kWeekdays[weekday], d, detail::kMonths[m - 1],
                  static_cast<long long>(y), hour, minute, second);
    return std::string(buf);
}

inline std::string http_date_now() {
    int64_t now = std::chrono::duration_cast<std::chrono::seconds>(
                      std::chrono::system_clock::now().time_since_epoch())
                      .count();
    return http_date_from_time_t(now);
}

// 解析 IMF-fixdate，失败返回 nullopt
inline std::optional<int64_t> parse_http_date(std::string_view s) {
    // 期望格式: "Sun, 06 Nov 1994 08:49:37 GMT"
    std::string str(trim(s));
    if (str.size() < 20) return std::nullopt;
    size_t comma = str.find(',');
    if (comma == std::string::npos) return std::nullopt;
    std::string rest = str.substr(comma + 1);
    int day = 0;
    char mon[4] = {0, 0, 0, 0};
    int year = 0, hour = 0, minute = 0, second = 0;
    if (std::sscanf(rest.c_str(), " %d %3s %d %d:%d:%d", &day, mon, &year, &hour, &minute,
                    &second) != 6) {
        return std::nullopt;
    }
    int month = 0;
    for (int i = 0; i < 12; ++i) {
        if (std::strncmp(mon, detail::kMonths[i], 3) == 0) {
            month = i + 1;
            break;
        }
    }
    if (month == 0) return std::nullopt;
    int64_t days = detail::days_from_civil(year, static_cast<unsigned>(month),
                                           static_cast<unsigned>(day));
    return days * 86400 + hour * 3600 + minute * 60 + second;
}

}  // namespace nova
