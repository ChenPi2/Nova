// nova/net/event_loop.h —— epoll 事件循环（Reactor）
// 定时器走 timerfd，退出信号走 signalfd，两者都作为普通 fd 的可读事件进 epoll。
// 回调由外部集中注册，EventLoop 不维护 fd 到回调的映射，工作线程可直接 mod_fd
// 重新武装 EPOLLONESHOT。
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

namespace nova {

class EventLoop {
public:
    using IoCallback = std::function<void(int fd, uint32_t events)>;
    using TimerCallback = std::function<void()>;
    using SignalCallback = std::function<void(int signo)>;

    static constexpr int kMaxEvents = 1024;

    EventLoop();
    ~EventLoop();

    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;

    bool init();
    void set_io_callback(IoCallback cb) { io_cb_ = std::move(cb); }

    bool add_fd(int fd, uint32_t events);
    bool mod_fd(int fd, uint32_t events);
    bool del_fd(int fd);

    // 周期定时器（毫秒），在 loop 线程里回调
    bool add_timer(int interval_ms, TimerCallback cb);
    // 注册关心的信号（内部用 signalfd，不占用信号处理函数）
    bool add_signals(const std::vector<int>& signals, SignalCallback cb);

    void loop();
    void stop() { running_.store(false, std::memory_order_relaxed); }

private:
    void handle_timer();
    void handle_signal();

    int epfd_ = -1;
    int timerfd_ = -1;
    int sigfd_ = -1;
    std::atomic<bool> running_{false};
    bool inited_ = false;

    IoCallback io_cb_;
    TimerCallback timer_cb_;
    SignalCallback signal_cb_;
};

}  // namespace nova
