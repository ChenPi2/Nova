// nova/common/gzip.h —— gzip 压缩（可选依赖 zlib）
// 编译期由 CMake 决定：找到 zlib 就定义 NOVA_WITH_ZLIB，否则 gzip_available() == false，
// 全项目自动降级（不压缩），代码不用改一行。
#pragma once

#include <string>
#include <string_view>

#ifdef NOVA_WITH_ZLIB
#include <zlib.h>
#endif

namespace nova {

inline bool gzip_available() {
#ifdef NOVA_WITH_ZLIB
    return true;
#else
    return false;
#endif
}

// 压缩成 gzip 容器格式（RFC 1952），即 HTTP 的 Content-Encoding: gzip
// 不可用时返回空串，调用方需判断
inline std::string gzip_compress(std::string_view input, int level = 6) {
#ifdef NOVA_WITH_ZLIB
    z_stream zs{};
    // windowBits = 15 + 16：15 位窗口 + 16 表示输出 gzip 头（而不是 zlib 头）
    if (deflateInit2(&zs, level, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
        return std::string();
    }
    zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(input.data()));
    zs.avail_in = static_cast<uInt>(input.size());

    std::string out;
    char buf[32768];
    int ret = Z_OK;
    do {
        zs.next_out = reinterpret_cast<Bytef*>(buf);
        zs.avail_out = static_cast<uInt>(sizeof(buf));
        ret = deflate(&zs, Z_FINISH);
        if (ret == Z_STREAM_ERROR) {
            deflateEnd(&zs);
            return std::string();
        }
        out.append(buf, sizeof(buf) - zs.avail_out);
    } while (ret != Z_STREAM_END);

    deflateEnd(&zs);
    return out;
#else
    (void)input;
    (void)level;
    return std::string();
#endif
}

// 判断 Content-Type 是否值得压缩
inline bool is_compressible_type(std::string_view content_type) {
    if (content_type.find("image/") != std::string_view::npos) return false;
    if (content_type.find("video/") != std::string_view::npos) return false;
    if (content_type.find("audio/") != std::string_view::npos) return false;
    if (content_type.find("zip") != std::string_view::npos) return false;
    if (content_type.find("gzip") != std::string_view::npos) return false;
    return content_type.find("text/") != std::string_view::npos ||
           content_type.find("application/json") != std::string_view::npos ||
           content_type.find("application/javascript") != std::string_view::npos ||
           content_type.find("xml") != std::string_view::npos;
}

}  // namespace nova
