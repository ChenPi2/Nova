// nova/common/logger.h —— 线程安全日志（header-only）
// 说明：这是同步写日志版本。原版 TinyWebServer 用的是异步日志（block_queue），
//      两版对比与取舍见 learning/week-02-*.md 的「异步日志」小节。
#pragma once

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "util.h"

namespace nova {

enum class LogLevel : int { kTrace = 0, kDebug = 1, kInfo = 2, kWarn = 3, kError = 4, kOff = 5 };

inline const char* log_level_name(LogLevel l) {
    switch (l) {
        case LogLevel::kTrace: return "TRACE";
        case LogLevel::kDebug: return "DEBUG";
        case LogLevel::kInfo: return "INFO ";
        case LogLevel::kWarn: return "WARN ";
        case LogLevel::kError: return "ERROR";
        default: return "OFF  ";
    }
}

class Logger {
public:
    static Logger& instance() {
        static Logger logger;
        return logger;
    }

    void set_level(LogLevel l) { level_.store(static_cast<int>(l), std::memory_order_relaxed); }
    LogLevel level() const { return static_cast<LogLevel>(level_.load(std::memory_order_relaxed)); }
    bool enabled(LogLevel l) const { return static_cast<int>(l) >= level_.load(std::memory_order_relaxed); }

    // file 只取文件名（__FILE__ 是完整路径，太长）
    void write(LogLevel l, const char* file, int line, const std::string& msg) {
        if (!enabled(l)) return;
        const char* base = std::strrchr(file, '/');
        base = (base == nullptr) ? file : base + 1;

        auto now = std::chrono::system_clock::now();
        auto us = std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch());
        int64_t sec = static_cast<int64_t>(us.count() / 1000000);
        int64_t micro = static_cast<int64_t>(us.count() % 1000000);

        std::string ts = http_date_from_time_t(sec);
        // "Sun, 06 Nov 1994 08:49:37 GMT" → "11:08:49"
        std::string hms = ts.size() >= 25 ? ts.substr(17, 8) : ts;

        std::string line_buf = nova::format("[%s.%06lld][%s][t%u][%s:%d] %s\n", hms.c_str(),
                                            static_cast<long long>(micro), log_level_name(l),
                                            static_cast<unsigned>(hash_tid()), base, line,
                                            msg.c_str());

        std::lock_guard<std::mutex> lock(mutex_);
        std::fwrite(line_buf.data(), 1, line_buf.size(), stdout);
        std::fflush(stdout);
    }

private:
    Logger() = default;
    static unsigned hash_tid() {
        return static_cast<unsigned>(std::hash<std::thread::id>{}(std::this_thread::get_id()));
    }

    std::atomic<int> level_{static_cast<int>(LogLevel::kInfo)};
    std::mutex mutex_;
};

#define NOVA_LOG_TRACE(msg) \
    ::nova::Logger::instance().write(::nova::LogLevel::kTrace, __FILE__, __LINE__, (msg))
#define NOVA_LOG_DEBUG(msg) \
    ::nova::Logger::instance().write(::nova::LogLevel::kDebug, __FILE__, __LINE__, (msg))
#define NOVA_LOG_INFO(msg) \
    ::nova::Logger::instance().write(::nova::LogLevel::kInfo, __FILE__, __LINE__, (msg))
#define NOVA_LOG_WARN(msg) \
    ::nova::Logger::instance().write(::nova::LogLevel::kWarn, __FILE__, __LINE__, (msg))
#define NOVA_LOG_ERROR(msg) \
    ::nova::Logger::instance().write(::nova::LogLevel::kError, __FILE__, __LINE__, (msg))

}  // namespace nova
