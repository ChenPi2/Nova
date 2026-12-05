#include "http_request.h"

#include <cstdlib>

#include "../common/util.h"

namespace nova {

const char* method_name(Method m) {
    switch (m) {
        case Method::kGet: return "GET";
        case Method::kPost: return "POST";
        case Method::kPut: return "PUT";
        case Method::kDelete: return "DELETE";
        case Method::kHead: return "HEAD";
        case Method::kOptions: return "OPTIONS";
        case Method::kPatch: return "PATCH";
        default: return "UNKNOWN";
    }
}

Method method_from_string(std::string_view s) {
    if (s == "GET") return Method::kGet;
    if (s == "POST") return Method::kPost;
    if (s == "PUT") return Method::kPut;
    if (s == "DELETE") return Method::kDelete;
    if (s == "HEAD") return Method::kHead;
    if (s == "OPTIONS") return Method::kOptions;
    if (s == "PATCH") return Method::kPatch;
    return Method::kUnknown;
}

const std::string* HttpRequest::find(std::string_view lowercase_name) const {
    auto it = header_map.find(std::string(lowercase_name));
    if (it == header_map.end()) return nullptr;
    return &it->second;
}

std::string HttpRequest::header(std::string_view lowercase_name, std::string def) const {
    const std::string* v = find(lowercase_name);
    return v == nullptr ? std::move(def) : *v;
}

std::string HttpRequest::query(std::string_view name, std::string def) const {
    auto it = query_params.find(std::string(name));
    return it == query_params.end() ? std::move(def) : it->second;
}

std::string HttpRequest::cookie(std::string_view name, std::string def) const {
    auto it = cookies.find(std::string(name));
    return it == cookies.end() ? std::move(def) : it->second;
}

void HttpRequest::clear() {
    method = Method::kUnknown;
    method_raw.clear();
    target.clear();
    path.clear();
    query_string.clear();
    version.clear();
    headers.clear();
    header_map.clear();
    query_params.clear();
    cookies.clear();
    body.clear();
    keep_alive = false;
    chunked = false;
    expect_continue = false;
}

// ---------------------------------------------------------------------------
// 解析器
// ---------------------------------------------------------------------------

void HttpParser::reset() {
    req_.clear();
    state_ = State::kRequestLine;
    error_status_ = 400;
    line_error_ = 400;
    header_bytes_ = 0;
    content_length_ = 0;
    body_read_ = 0;
    chunk_remaining_ = 0;
    seen_host_ = false;
}

HttpParser::Status HttpParser::fail(int status) {
    error_status_ = status;
    state_ = State::kError;
    return Status::kError;
}

bool HttpParser::take_line(Buffer& buf, std::string_view* line, bool* got) {
    std::string_view v = buf.view();
    size_t pos = v.find('\n');
    if (pos == std::string_view::npos) {
        if (v.size() > max_line_) return false;  // 一行超长 → 431
        *got = false;
        return true;
    }
    size_t len = pos;
    if (len > 0 && v[len - 1] == '\r') --len;
    if (len > max_line_) return false;
    *line = v.substr(0, len);
    buf.retrieve(pos + 1);
    *got = true;
    return true;
}

bool HttpParser::parse_request_line(std::string_view line) {
    // METHOD SP request-target SP HTTP-version
    size_t sp1 = line.find(' ');
    if (sp1 == std::string_view::npos) return false;
    size_t sp2 = line.find(' ', sp1 + 1);
    if (sp2 == std::string_view::npos) return false;

    std::string_view m = line.substr(0, sp1);
    std::string_view target = line.substr(sp1 + 1, sp2 - sp1 - 1);
    std::string_view ver = line.substr(sp2 + 1);

    req_.method_raw = std::string(m);
    req_.method = method_from_string(m);
    if (req_.method == Method::kUnknown) {
        line_error_ = 501;  // RFC 7231: 未识别的方法 → 501 Not Implemented
        return false;
    }

    if (ver != "HTTP/1.1" && ver != "HTTP/1.0") {
        line_error_ = 505;  // 版本不支持
        return false;
    }
    req_.version = std::string(ver);
    req_.keep_alive = (ver == "HTTP/1.1");  // HTTP/1.0 默认短连接

    // 绝对形式 http://host/path —— 去掉 scheme 与 host
    std::string_view t = target;
    if (starts_with(t, "http://") || starts_with(t, "https://")) {
        size_t slash = t.find('/', t.find("://") + 3);
        t = (slash == std::string_view::npos) ? std::string_view("/") : t.substr(slash);
    }
    if (t.empty()) {
        line_error_ = 400;  // request-target 不能为空
        return false;
    }

    req_.target = std::string(t);
    size_t qmark = t.find('?');
    if (qmark == std::string_view::npos) {
        req_.path = url_decode(t);
        req_.query_string.clear();
    } else {
        req_.path = url_decode(t.substr(0, qmark));
        req_.query_string = std::string(t.substr(qmark + 1));
    }
    if (req_.path.empty()) req_.path = "/";
    parse_query_params();
    return true;
}

bool HttpParser::parse_header_line(std::string_view line) {
    size_t colon = line.find(':');
    if (colon == std::string_view::npos) return false;

    std::string name = to_lower(trim(line.substr(0, colon)));
    std::string value(trim(line.substr(colon + 1)));
    if (name.empty()) return false;

    header_bytes_ += name.size() + value.size();
    if (header_bytes_ > max_line_ * 8) return false;  // 头部总量超限 → 431

    req_.headers.emplace_back(name, value);
    // 同名头部以第一个为准（Content-Length 等场景这样更安全）
    req_.header_map.emplace(name, value);

    if (name == "host") seen_host_ = true;
    return true;
}

void HttpParser::on_headers_done() {
    // HTTP/1.1 必须带 Host（RFC 7230 §5.4）
    if (req_.version == "HTTP/1.1" && !seen_host_) {
        fail(400);
        return;
    }

    const std::string* conn = req_.find("connection");
    if (conn != nullptr) {
        if (contains_ci(*conn, "close")) {
            req_.keep_alive = false;
        } else if (contains_ci(*conn, "keep-alive")) {
            req_.keep_alive = true;
        }
    }

    const std::string* te = req_.find("transfer-encoding");
    if (te != nullptr && contains_ci(*te, "chunked")) {
        req_.chunked = true;
        state_ = State::kChunkSize;
        return;
    }

    const std::string* cl = req_.find("content-length");
    if (cl != nullptr) {
        char* end = nullptr;
        long long n = std::strtoll(cl->c_str(), &end, 10);
        if (end == cl->c_str() || n < 0) {
            fail(400);
            return;
        }
        if (static_cast<size_t>(n) > max_body_) {
            fail(413);
            return;
        }
        content_length_ = static_cast<size_t>(n);
    }

    const std::string* expect = req_.find("expect");
    if (expect != nullptr && contains_ci(*expect, "100-continue")) {
        req_.expect_continue = true;
    }

    state_ = (content_length_ > 0) ? State::kBody : State::kDone;
}

void HttpParser::parse_query_params() {
    if (req_.query_string.empty()) return;
    for (std::string_view pair : split(req_.query_string, '&')) {
        if (pair.empty()) continue;
        size_t eq = pair.find('=');
        if (eq == std::string_view::npos) {
            req_.query_params[url_decode(pair)] = "";
        } else {
            req_.query_params[url_decode(pair.substr(0, eq))] = url_decode(pair.substr(eq + 1));
        }
    }
}

void HttpParser::parse_cookies() {
    const std::string* c = req_.find("cookie");
    if (c == nullptr) return;
    for (std::string_view part : split(*c, ';')) {
        std::string_view p = trim(part);
        if (p.empty()) continue;
        size_t eq = p.find('=');
        if (eq == std::string_view::npos) continue;
        req_.cookies[std::string(trim(p.substr(0, eq)))] = std::string(trim(p.substr(eq + 1)));
    }
}

HttpParser::Status HttpParser::parse(Buffer& buf) {
    while (state_ != State::kDone && state_ != State::kError) {
        switch (state_) {
            case State::kRequestLine: {
                std::string_view line;
                bool got = false;
                if (!take_line(buf, &line, &got)) return fail(431);
                if (!got) return Status::kIncomplete;
                if (line.empty()) continue;  // 容忍请求行前的空行
                if (!parse_request_line(line)) return fail(line_error_);
                state_ = State::kHeaders;
                continue;
            }
            case State::kHeaders: {
                std::string_view line;
                bool got = false;
                if (!take_line(buf, &line, &got)) return fail(431);
                if (!got) return Status::kIncomplete;
                if (line.empty()) {
                    on_headers_done();
                    continue;
                }
                if (!parse_header_line(line)) return fail(400);
                continue;
            }
            case State::kBody: {
                size_t need = content_length_ - body_read_;
                size_t take = std::min(buf.readable(), need);
                if (take > 0) {
                    req_.body.append(buf.peek(), take);
                    buf.retrieve(take);
                    body_read_ += take;
                }
                if (body_read_ < content_length_) return Status::kIncomplete;
                state_ = State::kDone;
                continue;
            }
            case State::kChunkSize: {
                std::string_view line;
                bool got = false;
                if (!take_line(buf, &line, &got)) return fail(431);
                if (!got) return Status::kIncomplete;
                if (line.empty()) continue;
                // chunk-size 后面可能跟 ";ext"
                size_t semi = line.find(';');
                std::string_view hex_part = trim(semi == std::string_view::npos
                                                     ? line
                                                     : line.substr(0, semi));
                if (hex_part.empty()) return fail(400);
                size_t value = 0;
                for (char c : hex_part) {
                    int v = hex_value(c);
                    if (v < 0) return fail(400);
                    value = value * 16 + static_cast<size_t>(v);
                    if (value > max_body_) return fail(413);
                }
                if (value == 0) {
                    state_ = State::kDone;  // 最后一块，忽略 trailer
                    continue;
                }
                if (req_.body.size() + value > max_body_) return fail(413);
                chunk_remaining_ = value;
                state_ = State::kChunkData;
                continue;
            }
            case State::kChunkData: {
                size_t take = std::min(buf.readable(), chunk_remaining_);
                if (take == 0) return Status::kIncomplete;
                req_.body.append(buf.peek(), take);
                buf.retrieve(take);
                chunk_remaining_ -= take;
                if (chunk_remaining_ == 0) state_ = State::kChunkDataEnd;
                continue;
            }
            case State::kChunkDataEnd: {
                std::string_view line;
                bool got = false;
                if (!take_line(buf, &line, &got)) return fail(400);
                if (!got) return Status::kIncomplete;
                if (!line.empty()) return fail(400);  // chunk 数据后必须是 CRLF
                state_ = State::kChunkSize;
                continue;
            }
            case State::kDone:
            case State::kError:
                break;
        }
    }

    if (state_ == State::kError) return Status::kError;
    parse_cookies();
    return Status::kComplete;
}

}  // namespace nova
