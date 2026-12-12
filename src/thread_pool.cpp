#include "thread_pool.hpp"

#include <unistd.h>

#include <utility>

ThreadPool::ThreadPool(std::size_t num_threads, Handler handler)
    : handler_(std::move(handler)) {
    if (num_threads == 0) num_threads = 1;
    workers_.reserve(num_threads);
    for (std::size_t i = 0; i < num_threads; ++i) {
        workers_.emplace_back([this] { worker_loop(); });
    }
}

ThreadPool::~ThreadPool() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    cv_.notify_all();
    for (auto& t : workers_) {
        if (t.joinable()) t.join();
    }
    // Workers finish whatever is still queued before exiting (see worker_loop),
    // so tasks_ is empty here. Close anything left over just in case.
    while (!tasks_.empty()) {
        ::close(tasks_.front());
        tasks_.pop();
    }
}

void ThreadPool::submit(int client_fd) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stop_) {
            ::close(client_fd);
            return;
        }
        tasks_.push(client_fd);
    }
    // Notify after unlocking so the woken worker doesn't immediately block on the mutex.
    cv_.notify_one();
}

void ThreadPool::worker_loop() {
    for (;;) {
        int fd;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            // The predicate guards against spurious wakeups and lost notifications.
            cv_.wait(lock, [this] { return stop_ || !tasks_.empty(); });
            if (stop_ && tasks_.empty()) return;  // drain queue, then exit
            fd = tasks_.front();
            tasks_.pop();
        }
        // Run the handler with the lock released so other workers can make progress.
        handler_(fd);
    }
}
