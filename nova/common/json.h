// nova/common/json.h —— 极简 JSON（header-only）
// 只做两件事：解析请求体、序列化响应体。
// 支持 object / array / string / number / bool / null，字符串转义齐全。
#pragma once

#include <cmath>
#include <cstdio>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "util.h"

namespace nova {

class Json {
public:
    enum class Type { kNull, kBool, kNumber, kString, kArray, kObject };

    Json() = default;
    Json(std::nullptr_t) {}  // NOLINT
    Json(bool b) : type_(Type::kBool), bool_(b) {}
    Json(double d) : type_(Type::kNumber), num_(d) {}
    Json(int i) : type_(Type::kNumber), num_(static_cast<double>(i)) {}
    Json(long long i) : type_(Type::kNumber), num_(static_cast<double>(i)) {}
    Json(std::string s) : type_(Type::kString), str_(std::move(s)) {}
    Json(const char* s) : type_(Type::kString), str_(s == nullptr ? "" : s) {}

    static Json array() {
        Json j;
        j.type_ = Type::kArray;
        return j;
    }
    static Json object() {
        Json j;
        j.type_ = Type::kObject;
        return j;
    }

    Type type() const { return type_; }
    bool is_null() const { return type_ == Type::kNull; }
    bool is_bool() const { return type_ == Type::kBool; }
    bool is_number() const { return type_ == Type::kNumber; }
    bool is_string() const { return type_ == Type::kString; }
    bool is_array() const { return type_ == Type::kArray; }
    bool is_object() const { return type_ == Type::kObject; }

    bool as_bool(bool def = false) const { return type_ == Type::kBool ? bool_ : def; }
    double as_number(double def = 0.0) const { return type_ == Type::kNumber ? num_ : def; }
    long long as_int(long long def = 0) const {
        return type_ == Type::kNumber ? static_cast<long long>(num_) : def;
    }
    const std::string& as_string() const { return str_; }

    // ---- object 访问 ----
    Json& operator[](const std::string& key) {
        if (type_ != Type::kObject) type_ = Type::kObject;
        return obj_[key];
    }
    bool has(const std::string& key) const {
        return type_ == Type::kObject && obj_.find(key) != obj_.end();
    }
    const Json& at(const std::string& key) const {
        static const Json kNull;
        if (type_ != Type::kObject) return kNull;
        auto it = obj_.find(key);
        return it == obj_.end() ? kNull : it->second;
    }
    std::string str_or(const std::string& key, const std::string& def) const {
        const Json& v = at(key);
        return v.is_string() ? v.as_string() : def;
    }
    long long int_or(const std::string& key, long long def) const {
        const Json& v = at(key);
        return v.is_number() ? v.as_int() : def;
    }

    // ---- array 访问 ----
    void push_back(Json v) {
        if (type_ != Type::kArray) type_ = Type::kArray;
        arr_.push_back(std::move(v));
    }
    std::vector<Json>& items() { return arr_; }
    const std::vector<Json>& items() const { return arr_; }

    size_t size() const {
        if (type_ == Type::kArray) return arr_.size();
        if (type_ == Type::kObject) return obj_.size();
        return 0;
    }

    // ---- 序列化 ----
    std::string dump() const {
        std::string out;
        dump_to(out);
        return out;
    }

    // ---- 解析 ----
    static std::optional<Json> parse(std::string_view text) {
        size_t pos = 0;
        Json out;
        if (!parse_value(text, pos, out)) return std::nullopt;
        skip_ws(text, pos);
        if (pos != text.size()) return std::nullopt;  // 尾部有垃圾
        return out;
    }

private:
    void dump_to(std::string& out) const {
        switch (type_) {
            case Type::kNull: out += "null"; break;
            case Type::kBool: out += bool_ ? "true" : "false"; break;
            case Type::kNumber: {
                if (std::isfinite(num_) && num_ == std::floor(num_) && std::fabs(num_) < 1e15) {
                    out += std::to_string(static_cast<long long>(num_));
                } else {
                    char buf[40];
                    std::snprintf(buf, sizeof(buf), "%.17g", num_);
                    out += buf;
                }
                break;
            }
            case Type::kString:
                out += '"';
                out += json_escape(str_);
                out += '"';
                break;
            case Type::kArray: {
                out += '[';
                for (size_t i = 0; i < arr_.size(); ++i) {
                    if (i != 0) out += ',';
                    arr_[i].dump_to(out);
                }
                out += ']';
                break;
            }
            case Type::kObject: {
                out += '{';
                bool first = true;
                for (const auto& kv : obj_) {
                    if (!first) out += ',';
                    first = false;
                    out += '"';
                    out += json_escape(kv.first);
                    out += "\":";
                    kv.second.dump_to(out);
                }
                out += '}';
                break;
            }
        }
    }

    static void skip_ws(std::string_view s, size_t& p) {
        while (p < s.size() &&
               (s[p] == ' ' || s[p] == '\t' || s[p] == '\n' || s[p] == '\r')) {
            ++p;
        }
    }

    static bool parse_value(std::string_view s, size_t& p, Json& out) {
        skip_ws(s, p);
        if (p >= s.size()) return false;
        char c = s[p];
        if (c == '{') return parse_object(s, p, out);
        if (c == '[') return parse_array(s, p, out);
        if (c == '"') {
            std::string str;
            if (!parse_string(s, p, str)) return false;
            out.type_ = Type::kString;
            out.str_ = std::move(str);
            return true;
        }
        if (s.compare(p, 4, "true") == 0) {
            p += 4;
            out.type_ = Type::kBool;
            out.bool_ = true;
            return true;
        }
        if (s.compare(p, 5, "false") == 0) {
            p += 5;
            out.type_ = Type::kBool;
            out.bool_ = false;
            return true;
        }
        if (s.compare(p, 4, "null") == 0) {
            p += 4;
            out = Json();
            return true;
        }
        return parse_number(s, p, out);
    }

    static bool parse_object(std::string_view s, size_t& p, Json& out) {
        ++p;  // '{'
        out.type_ = Type::kObject;
        skip_ws(s, p);
        if (p < s.size() && s[p] == '}') {
            ++p;
            return true;
        }
        while (true) {
            skip_ws(s, p);
            std::string key;
            if (!parse_string(s, p, key)) return false;
            skip_ws(s, p);
            if (p >= s.size() || s[p] != ':') return false;
            ++p;
            Json v;
            if (!parse_value(s, p, v)) return false;
            out.obj_[key] = std::move(v);
            skip_ws(s, p);
            if (p >= s.size()) return false;
            if (s[p] == ',') {
                ++p;
                continue;
            }
            if (s[p] == '}') {
                ++p;
                return true;
            }
            return false;
        }
    }

    static bool parse_array(std::string_view s, size_t& p, Json& out) {
        ++p;  // '['
        out.type_ = Type::kArray;
        skip_ws(s, p);
        if (p < s.size() && s[p] == ']') {
            ++p;
            return true;
        }
        while (true) {
            Json v;
            if (!parse_value(s, p, v)) return false;
            out.arr_.push_back(std::move(v));
            skip_ws(s, p);
            if (p >= s.size()) return false;
            if (s[p] == ',') {
                ++p;
                continue;
            }
            if (s[p] == ']') {
                ++p;
                return true;
            }
            return false;
        }
    }

    static bool parse_string(std::string_view s, size_t& p, std::string& out) {
        if (p >= s.size() || s[p] != '"') return false;
        ++p;
        out.clear();
        while (p < s.size()) {
            char c = s[p++];
            if (c == '"') return true;
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (p >= s.size()) return false;
            char esc = s[p++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    if (p + 4 > s.size()) return false;
                    unsigned cp = 0;
                    for (int i = 0; i < 4; ++i) {
                        int v = hex_value(s[p + static_cast<size_t>(i)]);
                        if (v < 0) return false;
                        cp = (cp << 4) | static_cast<unsigned>(v);
                    }
                    p += 4;
                    // 代理对
                    if (cp >= 0xD800 && cp <= 0xDBFF && p + 6 <= s.size() && s[p] == '\\' &&
                        s[p + 1] == 'u') {
                        unsigned lo = 0;
                        bool ok = true;
                        for (int i = 0; i < 4; ++i) {
                            int v = hex_value(s[p + 2 + static_cast<size_t>(i)]);
                            if (v < 0) {
                                ok = false;
                                break;
                            }
                            lo = (lo << 4) | static_cast<unsigned>(v);
                        }
                        if (ok && lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            p += 6;
                        }
                    }
                    // UTF-8 编码
                    if (cp < 0x80) {
                        out.push_back(static_cast<char>(cp));
                    } else if (cp < 0x800) {
                        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    } else if (cp < 0x10000) {
                        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    } else {
                        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
                        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
                        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    }
                    break;
                }
                default: return false;
            }
        }
        return false;
    }

    static bool parse_number(std::string_view s, size_t& p, Json& out) {
        size_t start = p;
        if (p < s.size() && (s[p] == '-' || s[p] == '+')) ++p;
        bool any = false;
        while (p < s.size() && s[p] >= '0' && s[p] <= '9') {
            ++p;
            any = true;
        }
        if (p < s.size() && s[p] == '.') {
            ++p;
            while (p < s.size() && s[p] >= '0' && s[p] <= '9') {
                ++p;
                any = true;
            }
        }
        if (!any) return false;
        if (p < s.size() && (s[p] == 'e' || s[p] == 'E')) {
            ++p;
            if (p < s.size() && (s[p] == '-' || s[p] == '+')) ++p;
            while (p < s.size() && s[p] >= '0' && s[p] <= '9') ++p;
        }
        out.type_ = Type::kNumber;
        out.num_ = std::strtod(std::string(s.substr(start, p - start)).c_str(), nullptr);
        return true;
    }

    Type type_ = Type::kNull;
    bool bool_ = false;
    double num_ = 0.0;
    std::string str_;
    std::vector<Json> arr_;
    std::map<std::string, Json> obj_;  // std::map 保证 dump 顺序稳定，便于测试
};

}  // namespace nova
