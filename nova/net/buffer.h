// nova/net/buffer.h —— 读/写缓冲区（header-only）
// 类似 muduo 的 Buffer：一个 vector + 读位置 + 写位置，避免每次读写都 memmove。
#pragma once

#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace nova {

class Buffer {
public:
    static constexpr size_t kDefaultInitial = 4096;

    explicit Buffer(size_t initial = kDefaultInitial) : buf_(initial) {}

    size_t readable() const { return w_ - r_; }
    size_t writable() const { return buf_.size() - w_; }
    bool empty() const { return readable() == 0; }

    const char* peek() const { return buf_.data() + r_; }
    std::string_view view() const { return std::string_view(buf_.data() + r_, readable()); }

    void retrieve(size_t n) {
        if (n >= readable()) {
            clear();
        } else {
            r_ += n;
        }
    }

    void clear() {
        r_ = 0;
        w_ = 0;
    }

    void append(const char* data, size_t n) {
        if (n == 0) return;
        ensure_writable(n);
        std::memcpy(buf_.data() + w_, data, n);
        w_ += n;
    }

    void append(std::string_view s) { append(s.data(), s.size()); }

    // 从 fd 读一次。返回 >0 读到的字节数；0 表示对端关闭；-1 表示出错（含 EAGAIN）
    ssize_t read_fd(int fd) {
        char stack_buf[65536];
        ssize_t n = ::read(fd, stack_buf, sizeof(stack_buf));
        if (n > 0) {
            append(stack_buf, static_cast<size_t>(n));
        }
        return n;
    }

    // 查找 "\r\n"，返回相对 peek() 的偏移；找不到返回 npos
    size_t find_crlf() const {
        std::string_view v = view();
        size_t pos = v.find("\r\n");
        return pos == std::string_view::npos ? std::string_view::npos : pos;
    }

private:
    void ensure_writable(size_t n) {
        if (writable() >= n) return;
        // 优先把前面已读走的部分腾出来（memmove 代价小于扩容）
        if (writable() + r_ >= n) {
            size_t rd = readable();
            if (rd > 0) {
                std::memmove(buf_.data(), buf_.data() + r_, rd);
            }
            r_ = 0;
            w_ = rd;
        } else {
            buf_.resize(std::max(w_ + n, buf_.size() * 2));
        }
    }

    std::vector<char> buf_;
    size_t r_ = 0;
    size_t w_ = 0;
};

}  // namespace nova
