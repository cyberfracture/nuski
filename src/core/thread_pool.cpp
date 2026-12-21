// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/core/thread_pool.h>

#include <cerrno>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <process.h>
#else
#include <pthread.h>
#include <unistd.h>
#endif

namespace nuski {
namespace {

struct WorkerThread {
    WorkerThread() = default;
    WorkerThread(const WorkerThread&) = delete;
    WorkerThread& operator=(const WorkerThread&) = delete;

    WorkerThread(WorkerThread&& other) noexcept {
#ifdef _WIN32
        handle = std::exchange(other.handle, std::uintptr_t{0});
        id = std::exchange(other.id, 0u);
#else
        thread = other.thread;
        active = std::exchange(other.active, false);
#endif
    }

    WorkerThread& operator=(WorkerThread&& other) noexcept {
#ifdef _WIN32
        handle = std::exchange(other.handle, std::uintptr_t{0});
        id = std::exchange(other.id, 0u);
#else
        thread = other.thread;
        active = std::exchange(other.active, false);
#endif
        return *this;
    }

#ifdef _WIN32
    bool joinable() const noexcept { return handle != 0; }
    bool isCurrent() const noexcept { return id == GetCurrentThreadId(); }

    void close() noexcept {
        CloseHandle(reinterpret_cast<HANDLE>(handle));
        handle = 0;
    }

    void join() noexcept {
        WaitForSingleObject(reinterpret_cast<HANDLE>(handle), INFINITE);
        close();
    }

    void detach() noexcept { close(); }

    std::uintptr_t handle = 0;
    unsigned id = 0;
#else
    bool joinable() const noexcept { return active; }
    bool isCurrent() const noexcept { return pthread_equal(thread, pthread_self()) != 0; }

    void join() noexcept {
        pthread_join(thread, nullptr);
        active = false;
    }

    void detach() noexcept {
        pthread_detach(thread);
        active = false;
    }

    pthread_t thread{};
    bool active = false;
#endif
};

} // namespace

struct ThreadPool::Impl {
    using Job = std::function<void()>;

    struct State {
        State(std::size_t count, std::size_t queueCapacity, std::size_t stackSizeBytes)
            : limit(count), capacity(queueCapacity), stackSize(stackSizeBytes) {
            workers.reserve(count);
        }

        const std::size_t limit;
        const std::size_t capacity;
        const std::size_t stackSize;
        std::mutex mutex;
        std::condition_variable ready;
        std::deque<Job> queue;
        std::vector<WorkerThread> workers;
        std::size_t active = 0;
        bool stopping = false;
    };

    Impl(std::size_t count, std::size_t queueCapacity, std::size_t stackSizeBytes) {
        if (count == 0 || queueCapacity == 0) {
            throw std::invalid_argument("ThreadPool requires positive worker and queue limits");
        }
        state = std::make_shared<State>(count, queueCapacity, stackSizeBytes);
    }

    ~Impl() {
        std::vector<WorkerThread> toJoin;
        {
            std::lock_guard lock(state->mutex);
            state->stopping = true;
            toJoin.swap(state->workers);
        }
        state->ready.notify_all();
        for (auto& worker : toJoin) {
            if (!worker.joinable()) continue;
            if (worker.isCurrent()) {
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
                state->workers.emplace_back(createWorker(state, state->stackSize));
            }
            state->queue.push_back(std::move(job));
        }
        state->ready.notify_one();
    }

    static void runWorker(void* argument) {
        using SharedState = std::shared_ptr<State>;
        std::unique_ptr<SharedState> holder(static_cast<SharedState*>(argument));
        work(std::move(*holder));
    }

#ifdef _WIN32
    static unsigned __stdcall workerMain(void* argument) {
        runWorker(argument);
        return 0;
    }

    static WorkerThread createWorker(const std::shared_ptr<State>& state, std::size_t stackSize) {
        if (stackSize > std::numeric_limits<unsigned>::max()) {
            throw std::invalid_argument("Worker thread stack size is too large");
        }
        auto holder = std::make_unique<std::shared_ptr<State>>(state);
        WorkerThread worker;
        const unsigned flags = stackSize == 0 ? 0u : STACK_SIZE_PARAM_IS_A_RESERVATION;
        const auto created = _beginthreadex(nullptr, static_cast<unsigned>(stackSize), workerMain,
                                            holder.get(), flags, &worker.id);
        if (created == 0) {
            throw std::system_error(errno, std::generic_category(), "Failed to create worker thread");
        }
        worker.handle = created;
        holder.release();
        return worker;
    }
#else
    static void* workerMain(void* argument) {
        runWorker(argument);
        return nullptr;
    }

    static std::size_t alignPosixStackSize(std::size_t requested) noexcept {
        const long minRaw = sysconf(_SC_THREAD_STACK_MIN);
        const std::size_t minSize = minRaw > 0 ? static_cast<std::size_t>(minRaw) : 65536u;
        const long pageRaw = sysconf(_SC_PAGESIZE);
        const std::size_t pageSize = pageRaw > 0 ? static_cast<std::size_t>(pageRaw) : 4096u;
        std::size_t size = requested < minSize ? minSize : requested;
        const std::size_t rem = size % pageSize;
        if (rem != 0 && size <= std::numeric_limits<std::size_t>::max() - (pageSize - rem)) {
            size += pageSize - rem;
        }
        return size;
    }

    static WorkerThread createWorker(const std::shared_ptr<State>& state, std::size_t stackSize) {
        auto holder = std::make_unique<std::shared_ptr<State>>(state);
        WorkerThread worker;
        pthread_attr_t attributes{};
        int result = pthread_attr_init(&attributes);
        if (result != 0) {
            throw std::system_error(result, std::generic_category(), "Failed to initialize thread attributes");
        }
        if (stackSize != 0) {
            result = pthread_attr_setstacksize(&attributes, alignPosixStackSize(stackSize));
        }
        if (result == 0) result = pthread_create(&worker.thread, &attributes, workerMain, holder.get());
        pthread_attr_destroy(&attributes);
        if (result != 0) {
            throw std::system_error(result, std::generic_category(), "Failed to create worker thread");
        }
        worker.active = true;
        holder.release();
        return worker;
    }
#endif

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

ThreadPool::ThreadPool(std::size_t workers, std::size_t queueCapacity, std::size_t stackSizeBytes)
    : impl_(std::make_unique<Impl>(workers, queueCapacity, stackSizeBytes)) {}

ThreadPool::~ThreadPool() = default;

void ThreadPool::enqueue(std::function<void()> job) {
    impl_->enqueue(std::move(job));
}

} // namespace nuski
