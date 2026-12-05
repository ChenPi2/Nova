#include "static_files.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "../common/gzip.h"
#include "../common/logger.h"
#include "../common/util.h"
#include "http_response.h"

namespace nova {

namespace {

struct FileStat {
    int64_t size = 0;
    int64_t mtime = 0;
    bool is_dir = false;
};

bool stat_path(const std::string& path, FileStat* out) {
    struct stat st {};
    if (::stat(path.c_str(), &st) != 0) return false;
    out->size = static_cast<int64_t>(st.st_size);
    out->mtime = static_cast<int64_t>(st.st_mtime);
    out->is_dir = S_ISDIR(st.st_mode);
    return true;
}

std::string make_etag(int64_t size, int64_t mtime) {
    return nova::format("\"%llx-%llx\"", static_cast<long long>(size),
                        static_cast<long long>(mtime));
}

bool read_file_range(const std::string& path, int64_t offset, size_t length, std::string* out) {
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    out->resize(length);
    size_t done = 0;
    while (done < length) {
        ssize_t n = ::pread(fd, &(*out)[done], length - done, offset + static_cast<int64_t>(done));
        if (n <= 0) break;
        done += static_cast<size_t>(n);
    }
    ::close(fd);
    out->resize(done);
    return done == length;
}

// 解析单段 Range。返回 false 表示语法非法（应回 416）
bool parse_range(const std::string& header_value, int64_t file_size, int64_t* start, int64_t* end) {
    std::string_view v = trim(header_value);
    if (!starts_with(v, "bytes=")) return false;
    v = v.substr(6);
    if (v.find(',') != std::string_view::npos) return false;  // 多段 Range 不支持 → 按整文件处理由调用方决定

    size_t dash = v.find('-');
    if (dash == std::string_view::npos) return false;
    std::string first(v.substr(0, dash));
    std::string second(v.substr(dash + 1));

    if (first.empty()) {
        // bytes=-N 最后 N 字节
        if (second.empty()) return false;
        long long n = std::strtoll(second.c_str(), nullptr, 10);
        if (n <= 0) return false;
        *start = (static_cast<int64_t>(n) >= file_size) ? 0 : file_size - static_cast<int64_t>(n);
        *end = file_size - 1;
    } else {
        long long s = std::strtoll(first.c_str(), nullptr, 10);
        if (s < 0 || s >= file_size) return false;
        *start = s;
        if (second.empty()) {
            *end = file_size - 1;
        } else {
            long long e = std::strtoll(second.c_str(), nullptr, 10);
            if (e < s) return false;
            *end = std::min<int64_t>(e, file_size - 1);
        }
    }
    return *start <= *end;
}

}  // namespace

const char* mime_type(const std::string& path) {
    size_t dot = path.rfind('.');
    std::string ext = (dot == std::string::npos) ? "" : to_lower(path.substr(dot));
    if (ext == ".html" || ext == ".htm") return "text/html; charset=utf-8";
    if (ext == ".css") return "text/css; charset=utf-8";
    if (ext == ".js") return "application/javascript; charset=utf-8";
    if (ext == ".json") return "application/json; charset=utf-8";
    if (ext == ".txt") return "text/plain; charset=utf-8";
    if (ext == ".xml") return "application/xml; charset=utf-8";
    if (ext == ".svg") return "image/svg+xml";
    if (ext == ".png") return "image/png";
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    if (ext == ".gif") return "image/gif";
    if (ext == ".webp") return "image/webp";
    if (ext == ".ico") return "image/x-icon";
    if (ext == ".mp4") return "video/mp4";
    if (ext == ".pdf") return "application/pdf";
    if (ext == ".woff") return "font/woff";
    if (ext == ".woff2") return "font/woff2";
    return "application/octet-stream";
}

bool StaticFileHandler::resolve_path(const std::string& url_path, std::string* fs_path) const {
    if (url_path.find('\0') != std::string::npos) return false;

    std::string rel;
    size_t i = 0;
    while (i < url_path.size()) {
        while (i < url_path.size() && url_path[i] == '/') ++i;
        size_t start = i;
        while (i < url_path.size() && url_path[i] != '/') ++i;
        if (i == start) continue;
        std::string seg = url_path.substr(start, i - start);
        if (seg == "..") return false;  // 目录穿越
        if (seg == ".") continue;
        rel += '/';
        rel += seg;
    }
    if (rel.empty()) rel = "/index.html";
    if (rel.back() == '/') rel += "index.html";

    *fs_path = root_ + rel;
    return true;
}

bool StaticFileHandler::serve_file(Context& ctx, const std::string& fs_path,
                                   const std::string& url_path, bool is_head) {
    FileStat st {};
    if (!stat_path(fs_path, &st)) return false;

    if (st.is_dir) {
        std::string index = fs_path;
        if (!index.empty() && index.back() != '/') index += '/';
        index += "index.html";
        if (!stat_path(index, &st)) return false;
        return serve_file(ctx, index, url_path + "/", is_head);
    }

    HttpResponse& res = ctx.res();
    const std::string etag = make_etag(st.size, st.mtime);
    const std::string last_modified = http_date_from_time_t(st.mtime);
    const bool has_range_header = ctx.req().find("range") != nullptr;

    res.set("ETag", etag);
    res.set("Last-Modified", last_modified);
    res.set("Accept-Ranges", "bytes");
    res.set("Cache-Control", "public, max-age=3600");

    // ---- 协商缓存：304 ----
    const std::string* inm = ctx.req().find("if-none-match");
    if (inm != nullptr && (trim(*inm) == etag || trim(*inm) == "*")) {
        res.status = 304;
        res.body.clear();
        res.set_content_length(0);
        res.remove("Content-Type");
        return true;
    }
    const std::string* ims = ctx.req().find("if-modified-since");
    if (inm == nullptr && ims != nullptr) {
        auto since = parse_http_date(*ims);
        if (since.has_value() && st.mtime <= *since) {
            res.status = 304;
            res.body.clear();
            res.set_content_length(0);
            res.remove("Content-Type");
            return true;
        }
    }

    // ---- gzip_static：存在 xxx.gz 就直接发预压缩文件（省 CPU，nginx 也这么做）----
    std::string serve_path = fs_path;
    bool gzip_served = false;
    if (gzip_static_ && !has_range_header) {
        const std::string* accept = ctx.req().find("accept-encoding");
        if (accept != nullptr && contains_ci(*accept, "gzip")) {
            FileStat gz {};
            std::string gz_path = fs_path + ".gz";
            if (stat_path(gz_path, &gz) && !gz.is_dir) {
                serve_path = gz_path;
                st.size = gz.size;
                gzip_served = true;
            }
        }
    }

    int64_t offset = 0;
    int64_t length = st.size;
    bool partial = false;

    const std::string* range = ctx.req().find("range");
    if (range != nullptr) {
        int64_t start = 0;
        int64_t end = 0;
        std::string_view rv = trim(*range);
        if (rv.find(',') != std::string_view::npos) {
            // 多段 Range 暂不支持：按完整响应返回（RFC 允许）
        } else if (parse_range(*range, st.size, &start, &end)) {
            offset = start;
            length = end - start + 1;
            partial = true;
        } else {
            res.status = 416;
            res.set("Content-Range", nova::format("bytes */%lld", static_cast<long long>(st.size)));
            res.set_content_type(mime_type(fs_path));
            res.set_content_length(0);
            return true;
        }
    }

    std::string data;
    if (!is_head) {
        if (!read_file_range(serve_path, offset, static_cast<size_t>(length), &data)) {
            NOVA_LOG_ERROR("read file failed: " + serve_path);
            ctx.res().reset();
            ctx.json_error(500, "failed to read file");
            return true;
        }
    }

    res.status = partial ? 206 : 200;
    res.set_content_type(mime_type(fs_path));  // 用原始文件名的类型，不是 .gz
    if (partial) {
        res.set("Content-Range",
                nova::format("bytes %lld-%lld/%lld", static_cast<long long>(offset),
                             static_cast<long long>(offset + length - 1),
                             static_cast<long long>(st.size)));
    }
    if (gzip_served) {
        res.set("Content-Encoding", "gzip");
        res.set("Vary", "Accept-Encoding");
    }
    res.set_content_length(static_cast<size_t>(length));
    if (is_head) {
        res.head_only = true;
        res.body.clear();
    } else {
        res.body = std::move(data);
    }
    return true;
}

bool StaticFileHandler::handle(Context& ctx) {
    const Method m = ctx.req().method;
    if (m != Method::kGet && m != Method::kHead) return false;

    std::string fs_path;
    if (!resolve_path(ctx.req().path, &fs_path)) {
        ctx.json_error(400, "invalid path");
        return true;
    }

    FileStat st {};
    if (!stat_path(fs_path, &st)) return false;  // 交给上层 404

    return serve_file(ctx, fs_path, ctx.req().path, m == Method::kHead);
}

}  // namespace nova
