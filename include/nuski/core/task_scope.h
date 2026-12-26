// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/thread_pool.h>
#include <algorithm>
#include <atomic>
#include <memory>
#include <string>
#include <vector>
#include <version>
#if defined(__cpp_lib_jthread)
#include <stop_token>
#endif

namespace nuski {

namespace detail {
// Some C++20 libraries omit the stop-token facility. Task workers only need
// to poll cancellation, and a copied token must outlive the original source.
class PollingStopSource {
    std::shared_ptr<std::atomic<bool>> flag_ = std::make_shared<std::atomic<bool>>(false);

public:
    class Token {
        friend class PollingStopSource;
        std::shared_ptr<const std::atomic<bool>> flag_;

    public:
        bool stop_requested() const noexcept { return flag_ && flag_->load(); }
    };

    Token get_token() const noexcept {
        Token token;
        token.flag_ = flag_;
        return token;
    }
    bool stop_requested() const noexcept { return flag_ && flag_->load(); }
    bool request_stop() noexcept { return flag_ && !flag_->exchange(true); }
};
} // namespace detail

#if !defined(__cpp_lib_jthread)
using TaskStopSource = detail::PollingStopSource;
using TaskStopToken = TaskStopSource::Token;
#else
using TaskStopSource = std::stop_source;
using TaskStopToken = std::stop_token;
#endif

struct TaskHandle {
    TaskStopSource source;
    // True means a terminal callback was queued. Cancellation also suppresses
    // callbacks already waiting in the event loop.
    Future<bool> posted;
    void cancel() noexcept { source.request_stop(); }
};

// Own on the event loop thread. Work receives (TaskStopToken, reportProgress)
// and must cooperate with cancellation. Only work runs on the pool.
class TaskScope {
    using Source = std::shared_ptr<TaskStopSource>;
    struct Entry {
        std::string key;
        std::weak_ptr<TaskStopSource> source;
    };
    std::vector<Entry> entries_;
    bool closed_{};

    Source start(std::string key) {
        if (closed_) throw std::logic_error("Task scope closed");
        std::erase_if(entries_, [](const Entry& e) { return e.source.expired(); });
        auto next = std::make_shared<TaskStopSource>();
        if (!key.empty()) {
            for (auto& entry : entries_) {
                if (entry.key != key) continue;
                auto old = entry.source.lock();
                entry.source = next;
                if (old) old->request_stop();
                return next;
            }
        }
        entries_.push_back({std::move(key), next});
        return next;
    }

    template<class Callback>
    static bool dispatch(const EventLoop::Poster& poster, Source state, Callback callback) {
        if (state->stop_requested()) return false;
        auto owned = std::make_shared<Callback>(std::move(callback));
        return poster.post([state, owned] {
            if (!state->stop_requested()) (*owned)();
        });
    }

public:
    using Progress = std::function<void(double)>;
    using Failure = std::function<void(std::exception_ptr)>;

    TaskScope() = default;
    TaskScope(const TaskScope&) = delete;
    TaskScope& operator=(const TaskScope&) = delete;
    ~TaskScope() { close(); }

    void cancelAll() noexcept {
        auto entries = std::move(entries_);
        for (auto& entry : entries)
            if (auto state = entry.source.lock()) state->request_stop();
    }
    void close() noexcept {
        closed_ = true;
        cancelAll();
    }

    // An empty key runs independently. Reusing a key cancels its previous job.
    // Queue admission failures propagate synchronously, like ThreadPool::submit.
    template<class Work, class Done>
    [[nodiscard]] TaskHandle run(ThreadPool& pool, EventLoop& loop, std::string key,
                                 Work work, Done done, Failure failed, Progress progress = {}) {
        if (!failed) throw std::invalid_argument("Missing task failure handler");
        auto state = start(std::move(key));
        auto poster = loop.poster();
        auto report = [poster, state, progress = std::move(progress)](double value) {
            if (progress) dispatch(poster, state, [progress, value] { progress(value); });
        };
        auto job = [state, poster, report, work = std::move(work), done = std::move(done),
                    failed = std::move(failed)]() mutable {
            if (state->stop_requested()) return false;
            try {
                const auto token = state->get_token();
                using Result = decltype(work(token, report));
                static_assert(!std::is_reference_v<Result>, "Tasks must return owned results");
                if constexpr (std::is_void_v<Result>) {
                    work(token, report);
                    return dispatch(poster, state, std::move(done));
                } else {
                    auto result = work(token, report);
                    return dispatch(poster, state, [done = std::move(done), result = std::move(result)]() mutable {
                        done(std::move(result));
                    });
                }
            } catch (...) {
                auto error = std::current_exception();
                return dispatch(poster, state, [failed, error] { failed(error); });
            }
        };
        return {*state, pool.submit(std::move(job))};
    }
};
} // namespace nuski
