// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

#include <nuski/core/signal.h>
#include <nuski/core/weak_ref.h>

namespace nuski {

namespace detail {

struct ReactiveNode {
    virtual ~ReactiveNode() = default;
    [[nodiscard]] virtual std::size_t depth() const noexcept = 0;
    virtual void flushNotify() = 0;

    bool queued = false;
    std::uint64_t lastFlushId = 0;
    std::size_t flushVisits = 0;
};

class ReactiveScheduler {
public:
    static ReactiveScheduler& instance() noexcept {
        thread_local ReactiveScheduler scheduler;
        return scheduler;
    }

    void enterBatch() noexcept { ++batchDepth_; }

    [[nodiscard]] bool leaveBatch() noexcept {
        if (batchDepth_ == 0) {
            return false;
        }
        --batchDepth_;
        return batchDepth_ == 0;
    }

    [[nodiscard]] std::uint64_t nextEpoch() noexcept { return ++dirtyEpoch_; }

    void schedule(const std::shared_ptr<ReactiveNode>& node) {
        if (!node || node->queued) {
            return;
        }
        const auto depth = node->depth();
        if (depth >= buckets_.size()) {
            buckets_.resize(depth + 1);
        }
        buckets_[depth].items.emplace_back(node);
        node->queued = true;
        if (pendingCount_ == 0) {
            minDepth_ = depth;
            maxDepth_ = depth;
        } else {
            minDepth_ = std::min(minDepth_, depth);
            maxDepth_ = std::max(maxDepth_, depth);
        }
        ++pendingCount_;
    }

    void clearPending() noexcept {
        if (pendingCount_ > 0) {
            const auto last = std::min(maxDepth_, buckets_.size() - 1);
            for (std::size_t depth = minDepth_; depth <= last; ++depth) {
                clearBucket(buckets_[depth]);
            }
        }
        pendingCount_ = 0;
        resetBounds();
    }

    void flush() {
        if (flushing_ || batchDepth_ > 0) {
            return;
        }
        flushing_ = true;
        const std::uint64_t flushId = ++flushId_;
        const std::uint64_t startEpoch = dirtyEpoch_;
        struct FlushGuard {
            ReactiveScheduler& self;
            bool committed = false;
            ~FlushGuard() {
                if (!committed) {
                    self.clearPending();
                }
                self.flushing_ = false;
            }
        } guard{*this};

        while (auto node = popLowestDepth()) {
            checkFlushLimit(*node, flushId, startEpoch);
            node->flushNotify();
        }
        guard.committed = true;
    }

private:
    static constexpr std::size_t kEmptyDepth = std::numeric_limits<std::size_t>::max();
    static constexpr std::size_t kMaxNodeFlushesPerFlush = 1024;
    static constexpr std::size_t kMaxFlushWaves = 4096;

    void checkFlushLimit(ReactiveNode& node, std::uint64_t flushId,
                         std::uint64_t startEpoch) const {
        if (dirtyEpoch_ - startEpoch > kMaxFlushWaves) {
            throw std::logic_error("Reactive cycle detected");
        }
        if (node.lastFlushId != flushId) {
            node.lastFlushId = flushId;
            node.flushVisits = 0;
        }
        if (++node.flushVisits > kMaxNodeFlushesPerFlush) {
            throw std::logic_error("Reactive cycle detected");
        }
    }

    struct Bucket {
        std::vector<std::weak_ptr<ReactiveNode>> items;
        std::size_t head = 0;

        [[nodiscard]] bool empty() const noexcept { return head >= items.size(); }

        void reset() noexcept {
            items.clear();
            head = 0;
        }

        std::weak_ptr<ReactiveNode> pop() noexcept {
            auto weak = std::move(items[head++]);
            if (head == items.size()) {
                reset();
            }
            return weak;
        }
    };

    static void clearBucket(Bucket& bucket) noexcept {
        for (std::size_t i = bucket.head; i < bucket.items.size(); ++i) {
            if (const auto node = bucket.items[i].lock()) {
                node->queued = false;
            }
        }
        bucket.reset();
    }

    void resetBounds() noexcept {
        minDepth_ = kEmptyDepth;
        maxDepth_ = 0;
    }

    std::shared_ptr<ReactiveNode> popLowestDepth() {
        while (pendingCount_ > 0 && minDepth_ <= maxDepth_) {
            auto& bucket = buckets_[minDepth_];
            if (bucket.empty()) {
                ++minDepth_;
                continue;
            }
            auto weak = bucket.pop();
            --pendingCount_;
            if (auto node = weak.lock()) {
                node->queued = false;
                return node;
            }
        }
        resetBounds();
        return {};
    }

    std::size_t batchDepth_ = 0;
    bool flushing_ = false;
    std::uint64_t dirtyEpoch_ = 0;
    std::uint64_t flushId_ = 0;
    std::size_t pendingCount_ = 0;
    std::size_t minDepth_ = kEmptyDepth;
    std::size_t maxDepth_ = 0;
    std::vector<Bucket> buckets_;
};

struct ReactiveAccess {
    template<class Node>
    static std::size_t depthOf(const Node& node) noexcept {
        return node.depth();
    }

    template<class Node, class Fn>
    static ScopedConnection onInvalidate(const Node& node, Fn&& fn) {
        return node.connectInvalidation(std::forward<Fn>(fn));
    }

    template<class Node>
    static std::function<std::uint64_t()> versionReader(const Node& node) {
        return node.makeVersionReader();
    }
};

// The slots share a lifetime token. Disconnecting the last slot lets a
// computed node return to lazy evaluation without counting callback copies.
template<class T>
class ReactiveSubscribers {
    struct Lifetime {};

    std::shared_ptr<Lifetime> retain() {
        auto token = lifetime_.lock();
        if (!token) {
            token = std::make_shared<Lifetime>();
            lifetime_ = token;
        }
        return token;
    }

public:
    [[nodiscard]] bool active() const noexcept { return signal_ && !lifetime_.expired(); }
    void close() noexcept { signal_.reset(); }
    void emit(const T& value) { signal_->emit(value); }

    template<class Fn>
    ScopedConnection subscribe(Fn&& callback) {
        if (!signal_) {
            return {};
        }
        return signal_->connect(
            [fn = std::forward<Fn>(callback), token = retain()]([[maybe_unused]] const T& value) mutable {
                if constexpr (std::invocable<Fn&, const T&>) {
                    std::invoke(fn, value);
                } else {
                    std::invoke(fn);
                }
            });
    }

    template<class Obj, class Fn>
    ScopedConnection subscribe(WeakRef<Obj> receiver, Fn&& callback) {
        return subscribe([receiver, fn = std::forward<Fn>(callback)](const T& value) mutable {
            receiver.invoke([&](Obj& target) {
                if constexpr (std::invocable<Fn&, Obj&, const T&>) {
                    std::invoke(fn, target, value);
                } else {
                    std::invoke(fn, target);
                }
            });
        });
    }

private:
    std::weak_ptr<Lifetime> lifetime_;
    std::optional<Signal<const T&>> signal_{std::in_place};
};

struct EvaluatingGuard {
    explicit EvaluatingGuard(bool& flag) noexcept : flag_(flag) { flag_ = true; }
    EvaluatingGuard(const EvaluatingGuard&) = delete;
    EvaluatingGuard& operator=(const EvaluatingGuard&) = delete;
    ~EvaluatingGuard() { flag_ = false; }

private:
    bool& flag_;
};

} // namespace detail

// Reactive graphs and batches use a thread-local scheduler per thread.
// RAII scope coalescing notifications across multiple Observable writes so
// downstream observers and Computed nodes evaluate and fire once on exit.
class ReactiveBatch {
public:
    ReactiveBatch() noexcept : uncaught_(std::uncaught_exceptions()) {
        detail::ReactiveScheduler::instance().enterBatch();
    }

    ReactiveBatch(const ReactiveBatch&) = delete;
    ReactiveBatch& operator=(const ReactiveBatch&) = delete;

    ~ReactiveBatch() noexcept(false) {
        auto& scheduler = detail::ReactiveScheduler::instance();
        if (!scheduler.leaveBatch()) {
            return;
        }
        if (std::uncaught_exceptions() > uncaught_) {
            scheduler.clearPending();
            return;
        }
        scheduler.flush();
    }

private:
    int uncaught_ = 0;
};

template<class T>
class Observable {
    struct State final : detail::ReactiveNode {
        explicit State(T initial) : value(std::move(initial)) {}

        [[nodiscard]] std::size_t depth() const noexcept override { return 0; }

        void flushNotify() override {
            if (!onChanged.active()) {
                return;
            }
            onChanged.emit(value);
        }

        void close() noexcept {
            alive = false;
            onChanged.close();
            invalidated.reset();
        }

        T value;
        std::uint64_t version = 0;
        bool alive = true;
        detail::ReactiveSubscribers<T> onChanged;
        std::optional<Signal<std::uint64_t>> invalidated{std::in_place};
    };

public:
    Observable()
        requires std::default_initializable<T>
        : state_(std::make_shared<State>(T{})) {}

    explicit Observable(T initial) : state_(std::make_shared<State>(std::move(initial))) {}

    Observable(const Observable&) = delete;
    Observable& operator=(const Observable&) = delete;
    Observable(Observable&&) noexcept = default;

    Observable& operator=(Observable&& other) noexcept {
        if (this != &other) {
            if (state_) {
                state_->close();
            }
            state_ = std::move(other.state_);
        }
        return *this;
    }

    ~Observable() {
        if (state_) {
            state_->close();
        }
    }

    [[nodiscard]] const T& get() const noexcept { return state_->value; }

    void set(T next) {
        if (state_->value == next) {
            return;
        }
        state_->value = std::move(next);
        ++state_->version;
        auto& scheduler = detail::ReactiveScheduler::instance();
        const auto epoch = scheduler.nextEpoch();
        if (state_->invalidated) {
            state_->invalidated->emit(epoch);
        }
        if (state_->onChanged.active()) {
            scheduler.schedule(state_);
        }
        scheduler.flush();
    }

    [[nodiscard]] std::uint64_t version() const noexcept { return state_->version; }
    [[nodiscard]] std::size_t depth() const noexcept { return 0; }

    template<class Fn>
    [[nodiscard]] ScopedConnection subscribe(Fn&& callback) const {
        return state_->onChanged.subscribe(std::forward<Fn>(callback));
    }

    template<class Obj, class Fn>
    [[nodiscard]] ScopedConnection subscribe(WeakRef<Obj> receiver, Fn&& callback) const {
        return state_->onChanged.subscribe(receiver, std::forward<Fn>(callback));
    }

private:
    friend struct detail::ReactiveAccess;

    template<class Fn>
    ScopedConnection connectInvalidation(Fn&& fn) const {
        if (!state_->alive || !state_->invalidated) {
            return {};
        }
        return state_->invalidated->connect(std::forward<Fn>(fn));
    }

    std::function<std::uint64_t()> makeVersionReader() const {
        return [weak = std::weak_ptr<State>(state_)]() -> std::uint64_t {
            const auto locked = weak.lock();
            return locked ? locked->version : 0;
        };
    }

    std::shared_ptr<State> state_;
};

template<class T>
class Computed {
    struct DepLink {
        std::function<std::uint64_t()> refreshAndVersion;
        std::uint64_t lastVersion = 0;
        std::uint64_t pendingVersion = 0;
        ScopedConnection connection;
    };

    struct State final : detail::ReactiveNode, std::enable_shared_from_this<State> {
        State(std::function<T()> fn, std::size_t depthValue)
            : compute(std::move(fn)), nodeDepth(depthValue) {}

        [[nodiscard]] std::size_t depth() const noexcept override { return nodeDepth; }

        void close() noexcept {
            alive = false;
            deps.clear();
            onChanged.close();
            invalidated.reset();
        }

        void markDirty(std::uint64_t epoch) {
            if (!alive || lastDirtyEpoch == epoch) {
                return;
            }
            lastDirtyEpoch = epoch;
            dirty = true;
            if (onChanged.active()) {
                detail::ReactiveScheduler::instance().schedule(this->shared_from_this());
            }
            if (invalidated) {
                invalidated->emit(epoch);
            }
        }

        bool depsNeedUpdate() {
            bool changed = !value;
            for (auto& dep : deps) {
                dep.pendingVersion = dep.refreshAndVersion();
                if (dep.pendingVersion != dep.lastVersion) {
                    changed = true;
                }
            }
            return changed;
        }

        void commitDepVersions() noexcept {
            for (auto& dep : deps) {
                dep.lastVersion = dep.pendingVersion;
            }
        }

        bool evaluate() {
            if (evaluating) {
                throw std::logic_error("Reactive cycle detected");
            }
            const detail::EvaluatingGuard guard(evaluating);
            if (!depsNeedUpdate()) {
                dirty = false;
                return false;
            }
            T next = compute();
            const bool changed = !value || !(*value == next);
            if (changed) {
                value.emplace(std::move(next));
                ++version;
            }
            // A throwing emplace leaves value empty. Retry before committing the inputs.
            commitDepVersions();
            dirty = false;
            return changed;
        }

        const T& get() {
            if (evaluating) {
                throw std::logic_error("Reactive cycle detected");
            }
            const bool wasInitialized = value.has_value();
            if (dirty || !value) {
                evaluate();
                if (!wasInitialized && !queued) {
                    notifiedVersion = version;
                }
            }
            return *value;
        }

        void emitIfChanged() {
            if (!value || version == notifiedVersion || !onChanged.active()) {
                return;
            }
            notifiedVersion = version;
            onChanged.emit(*value);
        }

        void flushNotify() override {
            if (!onChanged.active()) {
                return;
            }
            if (dirty || !value) {
                evaluate();
            }
            emitIfChanged();
        }

        template<class... Args>
        ScopedConnection subscribe(Args&&... args) {
            if (!onChanged.active()) {
                if (value && dirty) {
                    evaluate();
                }
                notifiedVersion = version;
            }
            return onChanged.subscribe(std::forward<Args>(args)...);
        }

        std::function<T()> compute;
        std::size_t nodeDepth = 1;
        std::vector<DepLink> deps;
        std::optional<T> value;
        std::uint64_t version = 0;
        std::uint64_t notifiedVersion = 0;
        std::uint64_t lastDirtyEpoch = 0;
        bool dirty = true;
        bool evaluating = false;
        bool alive = true;
        detail::ReactiveSubscribers<T> onChanged;
        std::optional<Signal<std::uint64_t>> invalidated{std::in_place};
    };

    template<class Dep>
    static void attachDep(const std::shared_ptr<State>& state, const Dep& dep) {
        DepLink link;
        link.refreshAndVersion = detail::ReactiveAccess::versionReader(dep);
        link.connection = detail::ReactiveAccess::onInvalidate(
            dep, [weak = std::weak_ptr<State>(state)](std::uint64_t epoch) {
                if (const auto locked = weak.lock()) {
                    locked->markDirty(epoch);
                }
            });
        state->deps.push_back(std::move(link));
    }

    template<class... Deps>
    static std::size_t computeDepth(const Deps&... deps) noexcept {
        std::size_t maxParent = 0;
        ((maxParent = std::max(maxParent, detail::ReactiveAccess::depthOf(deps))), ...);
        return maxParent + 1;
    }

    template<class Fn, class... Deps>
    static std::shared_ptr<State> createState(Fn&& compute, const Deps&... deps) {
        auto state = std::make_shared<State>(
            std::function<T()>(std::forward<Fn>(compute)), computeDepth(deps...));
        state->deps.reserve(sizeof...(Deps));
        (attachDep(state, deps), ...);
        return state;
    }

public:
    template<class Fn, class... Deps>
        requires (!std::same_as<std::remove_cvref_t<Fn>, Computed>) &&
                 std::invocable<std::decay_t<Fn>&>
    explicit Computed(Fn&& compute, const Deps&... deps)
        : state_(createState(std::forward<Fn>(compute), deps...)) {}

    template<class Fn, class... Deps>
    [[nodiscard]] static Computed make(Fn&& compute, const Deps&... deps) {
        return Computed(std::forward<Fn>(compute), deps...);
    }

    Computed(const Computed&) = delete;
    Computed& operator=(const Computed&) = delete;
    Computed(Computed&&) noexcept = default;

    Computed& operator=(Computed&& other) noexcept {
        if (this != &other) {
            if (state_) {
                state_->close();
            }
            state_ = std::move(other.state_);
        }
        return *this;
    }

    ~Computed() {
        if (state_) {
            state_->close();
        }
    }

    [[nodiscard]] const T& get() const { return state_->get(); }
    [[nodiscard]] std::uint64_t version() const noexcept { return state_->version; }
    [[nodiscard]] std::size_t depth() const noexcept { return state_->nodeDepth; }

    template<class Fn>
    [[nodiscard]] ScopedConnection subscribe(Fn&& callback) const {
        return state_->subscribe(std::forward<Fn>(callback));
    }

    template<class Obj, class Fn>
    [[nodiscard]] ScopedConnection subscribe(WeakRef<Obj> receiver, Fn&& callback) const {
        return state_->subscribe(receiver, std::forward<Fn>(callback));
    }

private:
    friend struct detail::ReactiveAccess;

    template<class Fn>
    ScopedConnection connectInvalidation(Fn&& fn) const {
        if (!state_->alive || !state_->invalidated) {
            return {};
        }
        return state_->invalidated->connect(std::forward<Fn>(fn));
    }

    std::function<std::uint64_t()> makeVersionReader() const {
        return [weak = std::weak_ptr<State>(state_)]() -> std::uint64_t {
            const auto locked = weak.lock();
            if (!locked) {
                return 0;
            }
            (void)locked->get();
            return locked->version;
        };
    }

    std::shared_ptr<State> state_;
};

template<class Fn, class... Deps>
Computed(Fn&&, const Deps&...)
    -> Computed<std::remove_cvref_t<std::invoke_result_t<std::decay_t<Fn>&>>>;

template<class Fn, class... Deps>
[[nodiscard]] auto makeComputed(Fn&& compute, const Deps&... deps) {
    using Value = std::remove_cvref_t<std::invoke_result_t<std::decay_t<Fn>&>>;
    return Computed<Value>::make(std::forward<Fn>(compute), deps...);
}

// Invokes callback immediately with the current value while target is alive,
// and subscribes to every subsequent change. Compatible with Widget::keep().
template<class Source, class Target, class Fn>
[[nodiscard]] ScopedConnection bindObservable(
    const Source& source, WeakRef<Target> target, Fn&& callback) {
    auto fn = std::make_shared<std::decay_t<Fn>>(std::forward<Fn>(callback));
    target.invoke([&](Target& obj) { std::invoke(*fn, obj, source.get()); });
    return source.subscribe(target, [fn = std::move(fn)](Target& obj, const auto& value) {
        std::invoke(*fn, obj, value);
    });
}

} // namespace nuski
