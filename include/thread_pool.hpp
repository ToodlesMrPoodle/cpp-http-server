#pragma once

#include <condition_variable>
#include <cstddef>
#include <functional>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

// A fixed-size pool of worker threads that pull client socket descriptors
// off a shared queue and hand each one to `handler`.
//
// The accept loop (producer) calls submit(fd); workers (consumers) block on a
// condition variable until there is work or the pool is shutting down.
class ThreadPool {
public:
    using Handler = std::function<void(int)>;

    ThreadPool(std::size_t num_threads, Handler handler);
    ~ThreadPool();

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    // Enqueue a connected client fd. Ownership of the fd passes to the pool.
    void submit(int client_fd);

    std::size_t size() const { return workers_.size(); }

private:
    void worker_loop();

    Handler handler_;
    std::vector<std::thread> workers_;
    std::queue<int> tasks_;
    std::mutex mutex_;
    std::condition_variable cv_;
    bool stop_ = false;
};
