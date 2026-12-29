// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/event_loop.h>
#include <nuski/ui/widget.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

namespace nuski::ui {

enum class Easing {
    Linear,
    Smoothstep,
    CubicOut,
    CubicIn,
    CubicInOut,
    QuadOut,
    BackOut,
    ElasticOut,
    BounceOut,
};

// Analytical solver for x'' + 2*zeta*omega*x' + omega^2*(x - target) = 0
// across underdamped (zeta < 1), critically damped (|zeta - 1| < 1e-4),
// and overdamped (zeta > 1) regimes with velocity-preserving retargeting.
class SpringSolver {
public:
    enum class Regime { Underdamped, CriticallyDamped, Overdamped };

    struct State {
        float position{};
        float velocity{};
        bool settled{};
    };

    SpringSolver() = default;
    SpringSolver(float position, float target, float velocity = 0.0f, float omega = 28.0f,
                 float dampingRatio = 1.0f);

    [[nodiscard]] Regime regime() const noexcept;
    [[nodiscard]] float omega() const noexcept { return omega_; }
    [[nodiscard]] float dampingRatio() const noexcept { return dampingRatio_; }
    [[nodiscard]] float target() const noexcept { return target_; }
    [[nodiscard]] float initialPosition() const noexcept { return initialPosition_; }
    [[nodiscard]] float initialVelocity() const noexcept { return initialVelocity_; }

    [[nodiscard]] State evaluate(double elapsedSeconds) const noexcept;
    [[nodiscard]] bool isSettled(double elapsedSeconds) const noexcept;
    [[nodiscard]] double maxSettleSeconds() const noexcept;

    void retarget(double elapsedSeconds, float newTarget);
    void retarget(double elapsedSeconds, float newTarget, float newOmega, float newDampingRatio);

    float posEpsilon{0.005f};
    float velEpsilon{0.05f};

private:
    static float sanitizeOmega(float omega) noexcept;
    static float sanitizeDamping(float dampingRatio) noexcept;
    State finishSample(double disp, double vel) const noexcept;
    State evalUnderdamped(double t, double d0, double v0) const noexcept;
    State evalCritical(double t, double d0, double v0) const noexcept;
    State evalOverdamped(double t, double d0, double v0) const noexcept;

    float initialPosition_{0.0f};
    float target_{0.0f};
    float initialVelocity_{0.0f};
    float omega_{28.0f};
    float dampingRatio_{1.0f};
};

// Analytical 2D spring wrapping two independent SpringSolver axes with
// velocity-preserving retargeting and impulse injection.
class Spring2D {
public:
    struct State {
        gfx::Vec2 position{};
        gfx::Vec2 velocity{};
        bool settled{};
    };

    Spring2D() = default;
    Spring2D(gfx::Vec2 pos, gfx::Vec2 target, gfx::Vec2 vel = {}, float omega = 28.0f,
             float dampingRatio = 1.0f);

    [[nodiscard]] float omega() const noexcept { return x_.omega(); }
    [[nodiscard]] float dampingRatio() const noexcept { return x_.dampingRatio(); }
    [[nodiscard]] gfx::Vec2 target() const noexcept { return {x_.target(), y_.target()}; }
    [[nodiscard]] gfx::Vec2 initialPosition() const noexcept {
        return {x_.initialPosition(), y_.initialPosition()};
    }
    [[nodiscard]] gfx::Vec2 initialVelocity() const noexcept {
        return {x_.initialVelocity(), y_.initialVelocity()};
    }

    [[nodiscard]] State evaluate(double elapsedSeconds) const noexcept;
    [[nodiscard]] bool isSettled(double elapsedSeconds) const noexcept;
    [[nodiscard]] double maxSettleSeconds() const noexcept;

    void retarget(double elapsedSeconds, gfx::Vec2 newTarget);
    void retarget(double elapsedSeconds, gfx::Vec2 newTarget, float newOmega,
                  float newDampingRatio);
    void impulse(double elapsedSeconds, gfx::Vec2 deltaVelocity);

private:
    SpringSolver x_;
    SpringSolver y_;
};

class Animator : public WeakAnchor {
public:
    explicit Animator(EventLoop& loop);
    ~Animator();
    Animator(const Animator&) = delete;
    Animator& operator=(const Animator&) = delete;

    bool reducedMotion{false};

    void tween(WeakRef<Widget> target, std::uint64_t trackKey, float from, float to, int durationMs,
               Easing easing, std::function<void(float)> onUpdate, std::function<void()> onDone = {});
    void tween(std::uint64_t trackKey, float from, float to, int durationMs, Easing easing,
               std::function<void(float)> onUpdate, std::function<void()> onDone = {});

    void spring(WeakRef<Widget> target, std::uint64_t trackKey, float from, float to,
                std::function<void(float)> onUpdate, std::function<void()> onDone = {},
                float omega = 28.0f, float dampingRatio = 1.0f);
    void spring(std::uint64_t trackKey, float from, float to, std::function<void(float)> onUpdate,
                std::function<void()> onDone = {}, float omega = 28.0f, float dampingRatio = 1.0f);

    [[nodiscard]] bool hasActive() const noexcept { return !tracks_.empty(); }
    [[nodiscard]] std::size_t activeCount() const noexcept { return tracks_.size(); }

    void cancel(std::uint64_t trackKey);
    void cancelAll();
    void tick();

private:
    enum class Kind { Tween, Spring };

    struct Track {
        std::uint64_t instanceId{};
        Kind kind{Kind::Tween};
        bool hasTarget{};
        WeakRef<Widget> target;
        Clock::Time startTime{};
        float from{};
        float to{};
        int durationMs{};
        Easing easing{Easing::Smoothstep};
        SpringSolver springSolver;
        std::function<void(float)> onUpdate;
        std::function<void()> onDone;
    };

    struct Sample {
        float value{};
        float velocity{};
        bool done{};
    };

    static Sample sampleTrack(const Track& track, Clock::Time now);
    static void invokeImmediate(const WeakRef<Widget>& target, bool hasTarget, float value,
                                std::function<void(float)> onUpdate, std::function<void()> onDone);

    void startTween(WeakRef<Widget> target, bool hasTarget, std::uint64_t trackKey, float from, float to,
                    int durationMs, Easing easing, std::function<void(float)> onUpdate,
                    std::function<void()> onDone);
    void startSpring(WeakRef<Widget> target, bool hasTarget, std::uint64_t trackKey, float from, float to,
                     std::function<void(float)> onUpdate, std::function<void()> onDone, float omega,
                     float dampingRatio);
    void stepTrack(std::uint64_t key, std::uint64_t instanceId, Clock::Time now);
    void eraseIfMatch(std::uint64_t key, std::uint64_t instanceId);
    void syncTimer();

    EventLoop& loop_;
    EventLoop::TimerId timerId_{};
    std::uint64_t nextInstanceId_{};
    std::unordered_map<std::uint64_t, Track> tracks_;
};

// First-Last-Invert-Play layout transition helper. Captures old widget bounds
// before relayout, then smoothly animates visual offset/bounds to new layout
// bounds using Animator springs while respecting reducedMotion.
class FlipAnimator : public WeakAnchor {
public:
    explicit FlipAnimator(Animator& animator, float omega = 28.0f, float dampingRatio = 1.0f);
    ~FlipAnimator();
    FlipAnimator(const FlipAnimator&) = delete;
    FlipAnimator& operator=(const FlipAnimator&) = delete;

    bool reducedMotion{false};
    float omega{28.0f};
    float dampingRatio{1.0f};

    void capture(Widget& widget);
    void captureChildren(Widget& container);
    void captureSubtree(Widget& root);
    void clearCaptured();

    void play(std::function<void(Widget&, RectF)> onStep = {}, std::function<void()> onDone = {});

    [[nodiscard]] bool isAnimating() const noexcept;
    [[nodiscard]] bool isAnimating(const Widget& widget) const noexcept;
    [[nodiscard]] std::size_t activeCount() const noexcept;
    [[nodiscard]] RectF visualBounds(const Widget& widget) const noexcept;
    [[nodiscard]] gfx::Vec2 visualOffset(const Widget& widget) const noexcept;

    void cancel(const Widget& widget);
    void cancelAll();

private:
    struct BatchDone {
        std::size_t remaining{};
        std::function<void()> onDone;
    };
    struct DeferScope;
    struct TrackGuard;
    using CallbackList = std::vector<std::function<void()>>;
    struct Snapshot {
        WeakRef<Widget> widget;
        RectF bounds{};
    };
    struct Transition {
        std::uint64_t trackKey{};
        WeakRef<Widget> widget;
        RectF from{};
        RectF to{};
        RectF current{};
        std::shared_ptr<BatchDone> batch;
    };

    static void invokeCallbacks(CallbackList& callbacks);
    void finishBatch(std::shared_ptr<BatchDone> batch);
    void pruneDead();
    void startTransition(NodeId id, Widget& widget, RectF from, RectF to,
                         const std::shared_ptr<std::function<void(Widget&, RectF)>>& stepFn,
                         const std::shared_ptr<BatchDone>& batch);
    void onTransitionUpdate(NodeId id, std::uint64_t trackKey, float progress,
                            const std::shared_ptr<std::function<void(Widget&, RectF)>>& stepFn);
    void finishTransition(NodeId id, std::uint64_t trackKey);

    Animator& animator_;
    std::unordered_map<NodeId, Snapshot> captured_;
    std::unordered_map<NodeId, Transition> active_;
    CallbackList* deferredCallbacks_{nullptr};
};

} // namespace nuski::ui
