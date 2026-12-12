#include <nuski/core/thread_pool.h>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace nuski {

struct ThreadPool::Impl {
    using Job = std::function<void()>;

    Impl(std::size_t count, std::size_t queueCapacity) : limit(count), capacity(queueCapacity) {
        if (count == 0 || queueCapacity == 0) {
            throw std::invalid_argument("ThreadPool requires positive worker and queue limits");
        }
        workers.reserve(count);
    }

    ~Impl() {
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        ready.notify_all();
        for (auto& worker : workers) {
            worker.join();
        }
    }

    void enqueue(Job job) {
        {
            std::lock_guard lock(mutex);
            if (stopping) {
                throw std::runtime_error("ThreadPool is stopping");
            }
            if (queue.size() >= capacity) {
                throw std::length_error("ThreadPool queue is full");
            }
            if (workers.size() < limit && queue.size() >= workers.size() - active) {
                workers.emplace_back([this] { work(); });
            }
            queue.push_back(std::move(job));
        }
        ready.notify_one();
    }

    void work() {
        std::unique_lock lock(mutex);
        for (;;) {
            ready.wait(lock, [this] { return stopping || !queue.empty(); });
            if (queue.empty()) {
                return;
            }
            auto job = std::move(queue.front());
            queue.pop_front();
            ++active;
            lock.unlock();
            job();
            job = nullptr;
            lock.lock();
            --active;
        }
    }

    const std::size_t limit;
    const std::size_t capacity;
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<Job> queue;
    std::vector<std::thread> workers;
    std::size_t active = 0;
    bool stopping = false;
};

ThreadPool::ThreadPool(std::size_t workers, std::size_t queueCapacity)
    : impl_(std::make_unique<Impl>(workers, queueCapacity)) {}

ThreadPool::~ThreadPool() = default;

void ThreadPool::enqueue(std::function<void()> job) {
    impl_->enqueue(std::move(job));
}

} // namespace nuski
