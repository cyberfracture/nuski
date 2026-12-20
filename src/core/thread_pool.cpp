// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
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

    struct State {
        State(std::size_t count, std::size_t queueCapacity)
            : limit(count), capacity(queueCapacity) {
            workers.reserve(count);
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

    Impl(std::size_t count, std::size_t queueCapacity) {
        if (count == 0 || queueCapacity == 0) {
            throw std::invalid_argument("ThreadPool requires positive worker and queue limits");
        }
        state = std::make_shared<State>(count, queueCapacity);
    }

    ~Impl() {
        std::vector<std::thread> toJoin;
        {
            std::lock_guard lock(state->mutex);
            state->stopping = true;
            toJoin.swap(state->workers);
        }
        state->ready.notify_all();
        const auto self = std::this_thread::get_id();
        for (auto& worker : toJoin) {
            if (!worker.joinable()) continue;
            if (worker.get_id() == self) {
                worker.detach();
            } else {
                worker.join();
            }
        }
    }

    void enqueue(Job job) {
        {
            std::lock_guard lock(state->mutex);
            if (state->stopping) {
                throw std::runtime_error("ThreadPool is stopping");
            }
            if (state->queue.size() >= state->capacity) {
                throw std::length_error("ThreadPool queue is full");
            }
            if (state->workers.size() < state->limit &&
                state->queue.size() >= state->workers.size() - state->active) {
                state->workers.emplace_back(
                    [shared = state]() mutable { work(std::move(shared)); });
            }
            state->queue.push_back(std::move(job));
        }
        state->ready.notify_one();
    }

    static void work(std::shared_ptr<State> state) {
        std::unique_lock lock(state->mutex);
        for (;;) {
            state->ready.wait(lock, [&state] { return state->stopping || !state->queue.empty(); });
            if (state->queue.empty()) {
                return;
            }
            auto job = std::move(state->queue.front());
            state->queue.pop_front();
            ++state->active;
            lock.unlock();
            job();
            job = nullptr;
            lock.lock();
            --state->active;
        }
    }

    std::shared_ptr<State> state;
};

ThreadPool::ThreadPool(std::size_t workers, std::size_t queueCapacity)
    : impl_(std::make_unique<Impl>(workers, queueCapacity)) {}

ThreadPool::~ThreadPool() = default;

void ThreadPool::enqueue(std::function<void()> job) {
    impl_->enqueue(std::move(job));
}

} // namespace nuski
