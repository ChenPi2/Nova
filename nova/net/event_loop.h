// nova/net/event_loop.h —— epoll 事件循环（Reactor）
// 设计说明（和原版 TinyWebServer 的差别，面试可讲）：
//   1. 定时器用 timerfd 而不是 SIGALRM —— 定时变成普通 fd 可读事件，不用信号；
//   2. 优雅退出用 signalfd 而不是 self-pipe —— 同样把信号变成 fd 事件；
//   3. 回调集中注册（set_io_callback），EventLoop 不维护 fd → 回调的映射表，
//      因此工作线程直接调 mod_fd 重新武装 EPOLLONESHOT 是安全的。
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
