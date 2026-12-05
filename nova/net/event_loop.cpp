#include "event_loop.h"

#include <signal.h>
#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <sys/timerfd.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <string>

#include "../common/logger.h"

namespace nova {

EventLoop::EventLoop() = default;

EventLoop::~EventLoop() {
    if (timerfd_ >= 0) ::close(timerfd_);
    if (sigfd_ >= 0) ::close(sigfd_);
    if (epfd_ >= 0) ::close(epfd_);
}

bool EventLoop::init() {
    epfd_ = ::epoll_create1(EPOLL_CLOEXEC);
    if (epfd_ < 0) {
        NOVA_LOG_ERROR(std::string("epoll_create1 failed: ") + std::strerror(errno));
        return false;
    }
    inited_ = true;
    return true;
}

bool EventLoop::add_fd(int fd, uint32_t events) {
    struct epoll_event ev {};
    ev.events = events;
    ev.data.fd = fd;
    if (::epoll_ctl(epfd_, EPOLL_CTL_ADD, fd, &ev) < 0) {
        NOVA_LOG_ERROR(std::string("epoll_ctl(ADD) failed: ") + std::strerror(errno));
        return false;
    }
    return true;
}

bool EventLoop::mod_fd(int fd, uint32_t events) {
    struct epoll_event ev {};
    ev.events = events;
    ev.data.fd = fd;
    if (::epoll_ctl(epfd_, EPOLL_CTL_MOD, fd, &ev) < 0) {
        // 连接已关闭时会 ENOENT/EBADF，属正常竞态，降级为 debug
        NOVA_LOG_DEBUG(std::string("epoll_ctl(MOD) fd=") + std::to_string(fd) + ": " +
                       std::strerror(errno));
        return false;
    }
    return true;
}

bool EventLoop::del_fd(int fd) {
    if (::epoll_ctl(epfd_, EPOLL_CTL_DEL, fd, nullptr) < 0) {
        NOVA_LOG_DEBUG(std::string("epoll_ctl(DEL) fd=") + std::to_string(fd) + ": " +
                       std::strerror(errno));
        return false;
    }
    return true;
}

bool EventLoop::add_timer(int interval_ms, TimerCallback cb) {
    timer_cb_ = std::move(cb);
    timerfd_ = ::timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (timerfd_ < 0) {
        NOVA_LOG_ERROR(std::string("timerfd_create failed: ") + std::strerror(errno));
        return false;
    }
    struct itimerspec its {};
    its.it_interval.tv_sec = interval_ms / 1000;
    its.it_interval.tv_nsec = static_cast<long>(interval_ms % 1000) * 1000000L;
    its.it_value = its.it_interval;
    if (::timerfd_settime(timerfd_, 0, &its, nullptr) < 0) {
        NOVA_LOG_ERROR(std::string("timerfd_settime failed: ") + std::strerror(errno));
        return false;
    }
    return add_fd(timerfd_, EPOLLIN);
}

bool EventLoop::add_signals(const std::vector<int>& signals, SignalCallback cb) {
    signal_cb_ = std::move(cb);

    sigset_t mask;
    ::sigemptyset(&mask);
    for (int s : signals) {
        ::sigaddset(&mask, s);
    }
    // 先屏蔽这些信号，否则默认行为（终止进程）会先生效
    if (::sigprocmask(SIG_BLOCK, &mask, nullptr) < 0) {
        NOVA_LOG_ERROR(std::string("sigprocmask failed: ") + std::strerror(errno));
        return false;
    }
    sigfd_ = ::signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
    if (sigfd_ < 0) {
        NOVA_LOG_ERROR(std::string("signalfd failed: ") + std::strerror(errno));
        return false;
    }
    return add_fd(sigfd_, EPOLLIN);
}

void EventLoop::handle_timer() {
    uint64_t expirations = 0;
    ssize_t n = ::read(timerfd_, &expirations, sizeof(expirations));
    if (n != static_cast<ssize_t>(sizeof(expirations))) return;
    if (expirations > 100) expirations = 100;  // 长时间阻塞后不要疯狂补跑
    for (uint64_t i = 0; i < expirations; ++i) {
        if (timer_cb_) timer_cb_();
    }
}

void EventLoop::handle_signal() {
    while (true) {
        struct signalfd_siginfo info {};
        ssize_t n = ::read(sigfd_, &info, sizeof(info));
        if (n != static_cast<ssize_t>(sizeof(info))) break;
        if (signal_cb_) signal_cb_(static_cast<int>(info.ssi_signo));
    }
}

void EventLoop::loop() {
    if (!inited_) {
        NOVA_LOG_ERROR("event loop not initialized");
        return;
    }
    running_.store(true, std::memory_order_relaxed);
    std::vector<struct epoll_event> events(kMaxEvents);

    while (running_.load(std::memory_order_relaxed)) {
        int n = ::epoll_wait(epfd_, events.data(), kMaxEvents, -1);
        if (n < 0) {
            if (errno == EINTR) continue;  // 被信号打断，重来
            NOVA_LOG_ERROR(std::string("epoll_wait failed: ") + std::strerror(errno));
            break;
        }
        for (int i = 0; i < n; ++i) {
            int fd = events[i].data.fd;
            uint32_t ev = events[i].events;
            if (fd == timerfd_) {
                handle_timer();
            } else if (fd == sigfd_) {
                handle_signal();
            } else if (io_cb_) {
                io_cb_(fd, ev);
            }
        }
    }
    running_.store(false, std::memory_order_relaxed);
}

}  // namespace nova
