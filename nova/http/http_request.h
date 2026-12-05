// nova/http/http_request.h —— HTTP/1.1 请求解析（状态机）
// 支持：请求行 / 头部 / Content-Length 体 / chunked 体 / keep-alive 判定 / 查询参数 / Cookie
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../net/buffer.h"

namespace nova {

enum class Method { kGet, kPost, kPut, kDelete, kHead, kOptions, kPatch, kUnknown };

const char* method_name(Method m);
Method method_from_string(std::string_view s);

struct HttpRequest {
    Method method = Method::kUnknown;
    std::string method_raw;
    std::string target;        // 原始 request-target，例如 /api/v1/users?id=1
    std::string path;          // URL 解码后的路径
    std::string query_string;  // 原始查询串（不含 '?'）
    std::string version;       // "HTTP/1.1"

    std::vector<std::pair<std::string, std::string>> headers;  // 保持原始顺序
    std::unordered_map<std::string, std::string> header_map;   // 键为小写
    std::unordered_map<std::string, std::string> query_params;
    std::unordered_map<std::string, std::string> cookies;

    std::string body;

    bool keep_alive = false;
    bool chunked = false;
    bool expect_continue = false;

    // 注意：name 必须是已经小写的名字，例如 "content-type"
    const std::string* find(std::string_view lowercase_name) const;
    std::string header(std::string_view lowercase_name, std::string def = {}) const;
    std::string query(std::string_view name, std::string def = {}) const;
    std::string cookie(std::string_view name, std::string def = {}) const;

    void clear();
};

class HttpParser {
public:
    enum class Status { kIncomplete, kComplete, kError };

    explicit HttpParser(size_t max_body = 8u * 1024 * 1024, size_t max_line = 8u * 1024)
        : max_body_(max_body), max_line_(max_line) {}

    // 从 buf 消费数据。返回 kComplete 表示一条完整请求已在 request() 里。
    Status parse(Buffer& buf);

    HttpRequest& request() { return req_; }
    const HttpRequest& request() const { return req_; }

    // 出错时对应的 HTTP 状态码（400 / 413 / 431 / 505）
    int error_status() const { return error_status_; }

    void reset();

private:
    enum class State {
        kRequestLine,
        kHeaders,
        kBody,
        kChunkSize,
        kChunkData,
        kChunkDataEnd,
        kDone,
        kError
    };

    bool take_line(Buffer& buf, std::string_view* line, bool* got);
    Status fail(int status);
    bool parse_request_line(std::string_view line);
    bool parse_header_line(std::string_view line);
    void on_headers_done();
    void parse_query_params();
    void parse_cookies();

    HttpRequest req_;
    State state_ = State::kRequestLine;
    int error_status_ = 400;

    size_t max_body_ = 8u * 1024 * 1024;
    size_t max_line_ = 8u * 1024;
    size_t header_bytes_ = 0;
    size_t content_length_ = 0;
    size_t body_read_ = 0;
    size_t chunk_remaining_ = 0;
    bool seen_host_ = false;
    int line_error_ = 400;  // 请求行解析失败时返回的状态码（可能是 505）
};

}  // namespace nova
