// nova/http/http_response.h —— HTTP/1.1 响应构造
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nova {

struct HttpResponse {
    int status = 200;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;

    bool chunked = false;           // 用 Transfer-Encoding: chunked 发送
    bool close_connection = false;  // 响应后关闭连接
    bool head_only = false;         // HEAD 请求：有 Content-Length 但不发 body

    void set(std::string name, std::string value);
    void remove(std::string_view name);
    bool has(std::string_view name) const;
    std::string get(std::string_view name, std::string def = {}) const;

    void set_content_type(std::string value);
    void set_content_length(size_t n);
    void reset();
};

const char* status_text(int code);

// 生成状态行 + 头部 + 空行（不含 body）
std::string build_response_head(const HttpResponse& res, bool keep_alive);

// chunked 分块封装
std::string chunk_encode(std::string_view data);
const char* chunk_end();

}  // namespace nova
