// nova/net/thread_pool.h —— 基于 std::thread 的线程池（header-only）
// 对比原版：原版用 pthread + 信号量 + 模板队列；这里用 C++17 标准库，等价但更短。
// 两者原理一样：任务队列 + 互斥锁 + 条件变量 + N 个阻塞等待的 worker。
#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

#include "../common/logger.h"

namespace nova {

class ThreadPool {
public:
    explicit ThreadPool(size_t threads) {
        if (threads == 0) threads = 1;
        workers_.reserve(threads);
        for (size_t i = 0; i < threads; ++i) {
            workers_.emplace_back([this] { worker_loop(); });
        }
    }

    ~ThreadPool() { stop(); }

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    void submit(std::function<void()> task) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) return;
            tasks_.push(std::move(task));
            pending_.fetch_add(1, std::memory_order_relaxed);
        }
        cv_.notify_one();
    }

    void stop() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) return;
            stopping_ = true;
        }
        cv_.notify_all();
        for (auto& t : workers_) {
            if (t.joinable()) t.join();
        }
        workers_.clear();
    }

    size_t size() const { return workers_.size(); }
    size_t pending() const { return pending_.load(std::memory_order_relaxed); }

private:
    void worker_loop() {
        while (true) {
            std::function<void()> task;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [this] { return stopping_ || !tasks_.empty(); });
                if (stopping_ && tasks_.empty()) return;
                task = std::move(tasks_.front());
                tasks_.pop();
            }
            pending_.fetch_sub(1, std::memory_order_relaxed);
            // 任务内部异常不能把 worker 线程带走
            try {
                task();
            } catch (const std::exception& e) {
                NOVA_LOG_ERROR(std::string("thread pool task threw: ") + e.what());
            } catch (...) {
                NOVA_LOG_ERROR("thread pool task threw unknown exception");
            }
        }
    }

    std::vector<std::thread> workers_;
    std::queue<std::function<void()>> tasks_;
    std::mutex mutex_;
    std::condition_variable cv_;
    bool stopping_ = false;
    std::atomic<size_t> pending_{0};
};

}  // namespace nova
