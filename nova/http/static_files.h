// nova/http/static_files.h —— 静态文件服务
// 支持：ETag / If-None-Match(304) / If-Modified-Since(304) / Range(206) / gzip_static / HEAD
#pragma once

#include <cstdint>
#include <string>

#include "../web/context.h"

namespace nova {

class StaticFileHandler {
public:
    explicit StaticFileHandler(std::string root_dir, bool enable_gzip_static = true)
        : root_(std::move(root_dir)), gzip_static_(enable_gzip_static) {}

    // true  = 已处理（包含它自己产生的 404 / 403 / 416）
    // false = 不是静态请求（交给路由的 404 逻辑）
    bool handle(Context& ctx);

    const std::string& root() const { return root_; }

private:
    bool resolve_path(const std::string& url_path, std::string* fs_path) const;
    bool serve_file(Context& ctx, const std::string& fs_path, const std::string& url_path,
                    bool is_head);

    std::string root_;
    bool gzip_static_;
};

// 按扩展名猜 Content-Type
const char* mime_type(const std::string& path);

}  // namespace nova
