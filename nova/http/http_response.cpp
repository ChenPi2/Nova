#include "http_response.h"

#include <algorithm>

#include "../common/util.h"

namespace nova {

namespace {
inline bool name_equal(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return true;
}
}  // namespace

void HttpResponse::set(std::string name, std::string value) {
    for (auto& kv : headers) {
        if (name_equal(kv.first, name)) {
            kv.second = std::move(value);
            return;
        }
    }
    headers.emplace_back(std::move(name), std::move(value));
}

void HttpResponse::remove(std::string_view name) {
    headers.erase(std::remove_if(headers.begin(), headers.end(),
                                 [&](const std::pair<std::string, std::string>& kv) {
                                     return name_equal(kv.first, name);
                                 }),
                  headers.end());
}

bool HttpResponse::has(std::string_view name) const {
    for (const auto& kv : headers) {
        if (name_equal(kv.first, name)) return true;
    }
    return false;
}

std::string HttpResponse::get(std::string_view name, std::string def) const {
    for (const auto& kv : headers) {
        if (name_equal(kv.first, name)) return kv.second;
    }
    return def;
}

void HttpResponse::set_content_type(std::string value) {
    set("Content-Type", std::move(value));
}

void HttpResponse::set_content_length(size_t n) {
    set("Content-Length", std::to_string(n));
}

void HttpResponse::reset() {
    status = 200;
    headers.clear();
    body.clear();
    chunked = false;
    close_connection = false;
    head_only = false;
}

const char* status_text(int code) {
    switch (code) {
        case 100: return "Continue";
        case 200: return "OK";
        case 201: return "Created";
        case 204: return "No Content";
        case 206: return "Partial Content";
        case 301: return "Moved Permanently";
        case 302: return "Found";
        case 304: return "Not Modified";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 408: return "Request Timeout";
        case 409: return "Conflict";
        case 411: return "Length Required";
        case 413: return "Payload Too Large";
        case 414: return "URI Too Long";
        case 415: return "Unsupported Media Type";
        case 416: return "Range Not Satisfiable";
        case 422: return "Unprocessable Entity";
        case 429: return "Too Many Requests";
        case 431: return "Request Header Fields Too Large";
        case 500: return "Internal Server Error";
        case 501: return "Not Implemented";
        case 502: return "Bad Gateway";
        case 503: return "Service Unavailable";
        case 505: return "HTTP Version Not Supported";
        default: return "Unknown";
    }
}

std::string build_response_head(const HttpResponse& res, bool keep_alive) {
    std::string out;
    out.reserve(256 + res.headers.size() * 48);
    out += "HTTP/1.1 ";
    out += std::to_string(res.status);
    out += ' ';
    out += status_text(res.status);
    out += "\r\n";

    // 先输出用户设置的头部（保持顺序），再补我们自己的
    for (const auto& kv : res.headers) {
        out += kv.first;
        out += ": ";
        out += kv.second;
        out += "\r\n";
    }

    if (!res.has("Date")) {
        out += "Date: ";
        out += http_date_now();
        out += "\r\n";
    }
    if (!res.has("Server")) {
        out += "Server: nova/2.0\r\n";
    }
    if (!res.chunked && !res.has("Content-Length")) {
        out += "Content-Length: ";
        out += std::to_string(res.body.size());
        out += "\r\n";
    }
    if (!res.has("Connection")) {
        out += keep_alive ? "Connection: keep-alive\r\n" : "Connection: close\r\n";
    }
    out += "\r\n";
    return out;
}

std::string chunk_encode(std::string_view data) {
    std::string out;
    if (data.empty()) return out;
    out.reserve(data.size() + 24);
    char head[24];
    std::snprintf(head, sizeof(head), "%zx\r\n", data.size());
    out += head;
    out.append(data.data(), data.size());
    out += "\r\n";
    return out;
}

const char* chunk_end() { return "0\r\n\r\n"; }

}  // namespace nova
