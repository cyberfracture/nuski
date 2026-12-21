// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <type_traits>
#include <utility>

#include <nuski/core/event_loop.h>

namespace nuski {

template<class T>
using Future = std::future<T>;

class ThreadPool {
public:
    explicit ThreadPool(std::size_t workers = 2, std::size_t queueCapacity = 256,
                        std::size_t stackSizeBytes = 0);
    // Drains the queue and joins the workers. Destroy the pool outside its jobs.
    ~ThreadPool();
    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    // Throws std::length_error if the waiting queue is full.
    template<class Work>
    [[nodiscard]] auto submit(Work&& work) -> Future<std::invoke_result_t<std::decay_t<Work>&>> {
        using Result = std::invoke_result_t<std::decay_t<Work>&>;
        auto task = std::make_shared<std::packaged_task<Result()>>(std::forward<Work>(work));
        auto future = task->get_future();
        enqueue([task = std::move(task)] { (*task)(); });
        return future;
    }

    // The future reports worker exceptions or whether a completion was queued.
    // The completion runs on the loop only if the receiver is still live.
    template<class T, class Work, class Done>
    [[nodiscard]] Future<bool> submitTo(EventLoop& loop, WeakRef<T> receiver,
                                        Work&& work, Done&& done) {
        using Result = std::invoke_result_t<std::decay_t<Work>&>;
        static_assert(!std::is_reference_v<Result>, "Loop completions require owned results");
        return submit([poster = loop.poster(), receiver,
                       work = std::forward<Work>(work), done = std::forward<Done>(done)]() mutable {
            if constexpr (std::is_void_v<Result>) {
                std::invoke(work);
                return poster.post(receiver, std::move(done));
            } else {
                return poster.post(receiver, [done = std::move(done),
                                              result = std::invoke(work)](T& target) mutable {
                    std::invoke(done, target, std::move(result));
                });
            }
        });
    }

private:
    void enqueue(std::function<void()> job);

    struct Impl;
    const std::unique_ptr<Impl> impl_;
};

class SerialLane final : private ThreadPool {
public:
    explicit SerialLane(std::size_t queueCapacity = 256, std::size_t stackSizeBytes = 0)
        : ThreadPool(1, queueCapacity, stackSizeBytes) {}
    using ThreadPool::submit;
    using ThreadPool::submitTo;
};

} // namespace nuski
