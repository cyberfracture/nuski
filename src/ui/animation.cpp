// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/animation.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <utility>
#include <vector>

namespace nuski::ui {
namespace {

constexpr int kTickIntervalMs = 16;
constexpr float kDefaultOmega = 28.0f;
constexpr float kDefaultDamping = 1.0f;
constexpr float kCriticalBand = 1e-4f;
constexpr float kFlipDeltaThreshold = 0.5f;
constexpr double kSpringMinMaxSeconds = 2.0;
constexpr double kSpringCapSeconds = 10.0;

std::uint64_t allocateFlipTrackKey() noexcept {
    static std::atomic<std::uint64_t> counter{0xF110000000000000ull};
    return counter.fetch_add(1, std::memory_order_relaxed) + 1;
}

constexpr float kPi = 3.14159265358979323846f;
constexpr float kLn2 = 0.69314718055994530942f;
constexpr float kBackC1 = 1.70158f;
constexpr float kBackC3 = kBackC1 + 1.0f;
constexpr float kBounceN1 = 7.5625f;
constexpr float kBounceD1 = 2.75f;

float easeLinear(float t) noexcept { return t; }
float easeLinearDeriv(float) noexcept { return 1.0f; }

float easeSmoothstep(float t) noexcept { return t * t * (3.0f - 2.0f * t); }
float easeSmoothstepDeriv(float t) noexcept { return 6.0f * t * (1.0f - t); }

float easeCubicOut(float t) noexcept {
    const float u = 1.0f - t;
    return 1.0f - u * u * u;
}
float easeCubicOutDeriv(float t) noexcept {
    const float u = 1.0f - t;
    return 3.0f * u * u;
}

float easeCubicIn(float t) noexcept { return t * t * t; }
float easeCubicInDeriv(float t) noexcept { return 3.0f * t * t; }

float easeCubicInOut(float t) noexcept {
    if (t < 0.5f) return 4.0f * t * t * t;
    const float u = 1.0f - t;
    return 1.0f - 4.0f * u * u * u;
}
float easeCubicInOutDeriv(float t) noexcept {
    if (t < 0.5f) return 12.0f * t * t;
    const float u = 1.0f - t;
    return 12.0f * u * u;
}

float easeQuadOut(float t) noexcept {
    const float u = 1.0f - t;
    return 1.0f - u * u;
}
float easeQuadOutDeriv(float t) noexcept { return 2.0f * (1.0f - t); }

float easeBackOut(float t) noexcept {
    const float u = t - 1.0f;
    return 1.0f + kBackC3 * u * u * u + kBackC1 * u * u;
}
float easeBackOutDeriv(float t) noexcept {
    const float u = t - 1.0f;
    return 3.0f * kBackC3 * u * u + 2.0f * kBackC1 * u;
}

float easeElasticOut(float t) noexcept {
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    constexpr float c4 = (2.0f * kPi) / 3.0f;
    return std::pow(2.0f, -10.0f * t) * std::sin((t * 10.0f - 0.75f) * c4) + 1.0f;
}
float easeElasticOutDeriv(float t) noexcept {
    if (t < 0.0f || t >= 1.0f) return 0.0f;
    constexpr float c4 = (2.0f * kPi) / 3.0f;
    const float decay = std::pow(2.0f, -10.0f * t);
    const float angle = (t * 10.0f - 0.75f) * c4;
    return decay * (-10.0f * kLn2 * std::sin(angle) + 10.0f * c4 * std::cos(angle));
}

float easeBounceOut(float t) noexcept {
    if (t < 1.0f / kBounceD1) return kBounceN1 * t * t;
    if (t < 2.0f / kBounceD1) {
        const float u = t - 1.5f / kBounceD1;
        return kBounceN1 * u * u + 0.75f;
    }
    if (t < 2.5f / kBounceD1) {
        const float u = t - 2.25f / kBounceD1;
        return kBounceN1 * u * u + 0.9375f;
    }
    const float u = t - 2.625f / kBounceD1;
    return kBounceN1 * u * u + 0.984375f;
}
float easeBounceOutDeriv(float t) noexcept {
    if (t < 1.0f / kBounceD1) return 2.0f * kBounceN1 * t;
    if (t < 2.0f / kBounceD1) return 2.0f * kBounceN1 * (t - 1.5f / kBounceD1);
    if (t < 2.5f / kBounceD1) return 2.0f * kBounceN1 * (t - 2.25f / kBounceD1);
    return 2.0f * kBounceN1 * (t - 2.625f / kBounceD1);
}

using EaseFn = float (*)(float) noexcept;

constexpr std::array<EaseFn, 9> kEaseTable = {
    easeLinear,  easeSmoothstep, easeCubicOut,   easeCubicIn,   easeCubicInOut,
    easeQuadOut, easeBackOut,    easeElasticOut, easeBounceOut,
};

constexpr std::array<EaseFn, 9> kEaseDerivTable = {
    easeLinearDeriv,  easeSmoothstepDeriv, easeCubicOutDeriv,
    easeCubicInDeriv, easeCubicInOutDeriv, easeQuadOutDeriv,
    easeBackOutDeriv, easeElasticOutDeriv, easeBounceOutDeriv,
};

float evalEase(Easing easing, float t) noexcept {
    const auto index = static_cast<std::size_t>(easing);
    return index < kEaseTable.size() ? kEaseTable[index](t) : t;
}

float evalEaseDeriv(Easing easing, float t) noexcept {
    const auto index = static_cast<std::size_t>(easing);
    return index < kEaseDerivTable.size() ? kEaseDerivTable[index](t) : 1.0f;
}

double elapsedSeconds(Clock::Time start, Clock::Time now) {
    auto diff = (now - start).count();
    return diff > 0 ? double(diff) * 0.001 : 0.0;
}

void callUpdate(const WeakRef<Widget>& target, bool hasTarget,
                const std::function<void(float)>& onUpdate, float value) {
    if (!onUpdate) return;
    if (!hasTarget) {
        onUpdate(value);
        return;
    }
    target.invoke([&](Widget&) { onUpdate(value); });
}

void callDone(const WeakRef<Widget>& target, bool hasTarget, const std::function<void()>& onDone) {
    if (!onDone) return;
    if (!hasTarget) {
        onDone();
        return;
    }
    target.invoke([&](Widget&) { onDone(); });
}

bool rectsDiffer(RectF a, RectF b) noexcept {
    return std::abs(a.x - b.x) >= kFlipDeltaThreshold ||
           std::abs(a.y - b.y) >= kFlipDeltaThreshold ||
           std::abs(a.width - b.width) >= kFlipDeltaThreshold ||
           std::abs(a.height - b.height) >= kFlipDeltaThreshold;
}

RectF lerpRect(RectF a, RectF b, float p) noexcept {
    return {
        a.x + (b.x - a.x) * p,
        a.y + (b.y - a.y) * p,
        std::max(0.0f, a.width + (b.width - a.width) * p),
        std::max(0.0f, a.height + (b.height - a.height) * p),
    };
}

} // namespace

SpringSolver::SpringSolver(float position, float target, float velocity, float omega,
                           float dampingRatio)
    : initialPosition_(position),
      target_(target),
      initialVelocity_(velocity),
      omega_(sanitizeOmega(omega)),
      dampingRatio_(sanitizeDamping(dampingRatio)) {
}

float SpringSolver::sanitizeOmega(float omega) noexcept {
    return (std::isfinite(omega) && omega > 0.0f) ? omega : kDefaultOmega;
}

float SpringSolver::sanitizeDamping(float dampingRatio) noexcept {
    return (std::isfinite(dampingRatio) && dampingRatio > 0.0f) ? dampingRatio : kDefaultDamping;
}

SpringSolver::Regime SpringSolver::regime() const noexcept {
    if (std::abs(dampingRatio_ - 1.0f) < kCriticalBand) return Regime::CriticallyDamped;
    return dampingRatio_ < 1.0f ? Regime::Underdamped : Regime::Overdamped;
}

SpringSolver::State SpringSolver::finishSample(double disp, double vel) const noexcept {
    if (std::abs(disp) < double(posEpsilon) && std::abs(vel) < double(velEpsilon))
        return {target_, 0.0f, true};
    return {float(double(target_) + disp), float(vel), false};
}

SpringSolver::State SpringSolver::evalCritical(double t, double d0, double v0) const noexcept {
    const double w = double(omega_);
    const double c = v0 + w * d0;
    const double decay = std::exp(-w * t);
    const double d = (d0 + c * t) * decay;
    const double v = (v0 - w * c * t) * decay;
    return finishSample(d, v);
}

SpringSolver::State SpringSolver::evalUnderdamped(double t, double d0, double v0) const noexcept {
    const double w = double(omega_);
    const double z = double(dampingRatio_);
    const double alpha = z * w;
    const double wd = w * std::sqrt(std::max(0.0, 1.0 - z * z));
    const double b = (v0 + alpha * d0) / wd;
    const double decay = std::exp(-alpha * t);
    const double cs = std::cos(wd * t);
    const double sn = std::sin(wd * t);
    const double d = decay * (d0 * cs + b * sn);
    const double v = decay * (v0 * cs - ((alpha * v0 + w * w * d0) / wd) * sn);
    return finishSample(d, v);
}

SpringSolver::State SpringSolver::evalOverdamped(double t, double d0, double v0) const noexcept {
    const double w = double(omega_);
    const double z = double(dampingRatio_);
    const double root = std::sqrt(std::max(0.0, z * z - 1.0));
    const double gamma = w * root;
    const double r2 = -w * (z + root);
    const double r1 = (w * w) / r2;
    const double c1 = (v0 - r2 * d0) / (2.0 * gamma);
    const double c2 = d0 - c1;
    const double e1 = std::exp(r1 * t);
    const double e2 = std::exp(r2 * t);
    const double d = c1 * e1 + c2 * e2;
    const double v = r1 * c1 * e1 + r2 * c2 * e2;
    return finishSample(d, v);
}

SpringSolver::State SpringSolver::evaluate(double elapsedSeconds) const noexcept {
    const double t = elapsedSeconds > 0.0 ? elapsedSeconds : 0.0;
    const double d0 = double(initialPosition_) - double(target_);
    const double v0 = double(initialVelocity_);
    switch (regime()) {
    case Regime::Underdamped:
        return evalUnderdamped(t, d0, v0);
    case Regime::CriticallyDamped:
        return evalCritical(t, d0, v0);
    case Regime::Overdamped:
        return evalOverdamped(t, d0, v0);
    }
    return evalCritical(t, d0, v0);
}

bool SpringSolver::isSettled(double elapsedSeconds) const noexcept {
    return evaluate(elapsedSeconds).settled;
}

double SpringSolver::maxSettleSeconds() const noexcept {
    const double w = double(omega_);
    const double z = double(dampingRatio_);
    double decayRate = w;
    if (regime() == Regime::Underdamped) {
        decayRate = z * w;
    } else if (regime() == Regime::Overdamped) {
        decayRate = w / (z + std::sqrt(std::max(0.0, z * z - 1.0)));
    }
    return std::clamp(12.0 / std::max(0.1, decayRate), kSpringMinMaxSeconds, kSpringCapSeconds);
}

void SpringSolver::retarget(double elapsedSeconds, float newTarget) {
    const auto st = evaluate(elapsedSeconds);
    initialPosition_ = st.position;
    initialVelocity_ = st.velocity;
    target_ = newTarget;
}

void SpringSolver::retarget(double elapsedSeconds, float newTarget, float newOmega,
                            float newDampingRatio) {
    retarget(elapsedSeconds, newTarget);
    omega_ = sanitizeOmega(newOmega);
    dampingRatio_ = sanitizeDamping(newDampingRatio);
}

Spring2D::Spring2D(gfx::Vec2 pos, gfx::Vec2 target, gfx::Vec2 vel, float omega, float dampingRatio)
    : x_(pos.x, target.x, vel.x, omega, dampingRatio),
      y_(pos.y, target.y, vel.y, omega, dampingRatio) {
}

Spring2D::State Spring2D::evaluate(double elapsedSeconds) const noexcept {
    const auto sx = x_.evaluate(elapsedSeconds);
    const auto sy = y_.evaluate(elapsedSeconds);
    return {{sx.position, sy.position}, {sx.velocity, sy.velocity}, sx.settled && sy.settled};
}

bool Spring2D::isSettled(double elapsedSeconds) const noexcept {
    return x_.isSettled(elapsedSeconds) && y_.isSettled(elapsedSeconds);
}

double Spring2D::maxSettleSeconds() const noexcept {
    return std::max(x_.maxSettleSeconds(), y_.maxSettleSeconds());
}

void Spring2D::retarget(double elapsedSeconds, gfx::Vec2 newTarget) {
    x_.retarget(elapsedSeconds, newTarget.x);
    y_.retarget(elapsedSeconds, newTarget.y);
}

void Spring2D::retarget(double elapsedSeconds, gfx::Vec2 newTarget, float newOmega,
                        float newDampingRatio) {
    x_.retarget(elapsedSeconds, newTarget.x, newOmega, newDampingRatio);
    y_.retarget(elapsedSeconds, newTarget.y, newOmega, newDampingRatio);
}

void Spring2D::impulse(double elapsedSeconds, gfx::Vec2 deltaVelocity) {
    const auto st = evaluate(elapsedSeconds);
    const float px = x_.posEpsilon;
    const float vx = x_.velEpsilon;
    const float py = y_.posEpsilon;
    const float vy = y_.velEpsilon;
    x_ = SpringSolver(st.position.x, x_.target(), st.velocity.x + deltaVelocity.x, x_.omega(),
                      x_.dampingRatio());
    y_ = SpringSolver(st.position.y, y_.target(), st.velocity.y + deltaVelocity.y, y_.omega(),
                      y_.dampingRatio());
    x_.posEpsilon = px;
    x_.velEpsilon = vx;
    y_.posEpsilon = py;
    y_.velEpsilon = vy;
}

Animator::Animator(EventLoop& loop) : loop_(loop) {
}

Animator::~Animator() {
    detachLifetime();
    if (timerId_) {
        loop_.cancelTimer(timerId_);
        timerId_ = 0;
    }
}

Animator::Sample Animator::sampleTrack(const Track& track, Clock::Time now) {
    if (track.kind == Kind::Tween) {
        auto elapsedMs = std::max<std::int64_t>(0, (now - track.startTime).count());
        if (track.durationMs <= 0 || elapsedMs >= track.durationMs) return {track.to, 0.0f, true};
        float t = float(elapsedMs) / float(track.durationMs);
        float value = track.from + (track.to - track.from) * evalEase(track.easing, t);
        float vel = (track.to - track.from) * evalEaseDeriv(track.easing, t) /
                    (float(track.durationMs) * 0.001f);
        return {value, vel, false};
    }
    const double t = elapsedSeconds(track.startTime, now);
    const auto st = track.springSolver.evaluate(t);
    if (st.settled || t >= track.springSolver.maxSettleSeconds())
        return {track.springSolver.target(), 0.0f, true};
    return {st.position, st.velocity, false};
}

void Animator::invokeImmediate(const WeakRef<Widget>& target, bool hasTarget, float value,
                               std::function<void(float)> onUpdate, std::function<void()> onDone) {
    callUpdate(target, hasTarget, onUpdate, value);
    callDone(target, hasTarget, onDone);
}

void Animator::tween(WeakRef<Widget> target, std::uint64_t trackKey, float from, float to,
                     int durationMs, Easing easing, std::function<void(float)> onUpdate,
                     std::function<void()> onDone) {
    startTween(std::move(target), true, trackKey, from, to, durationMs, easing, std::move(onUpdate),
               std::move(onDone));
}

void Animator::tween(std::uint64_t trackKey, float from, float to, int durationMs, Easing easing,
                     std::function<void(float)> onUpdate, std::function<void()> onDone) {
    startTween({}, false, trackKey, from, to, durationMs, easing, std::move(onUpdate),
               std::move(onDone));
}

void Animator::spring(WeakRef<Widget> target, std::uint64_t trackKey, float from, float to,
                      std::function<void(float)> onUpdate, std::function<void()> onDone,
                      float omega, float dampingRatio) {
    startSpring(std::move(target), true, trackKey, from, to, std::move(onUpdate), std::move(onDone),
                omega, dampingRatio);
}

void Animator::spring(std::uint64_t trackKey, float from, float to,
                      std::function<void(float)> onUpdate, std::function<void()> onDone,
                      float omega, float dampingRatio) {
    startSpring({}, false, trackKey, from, to, std::move(onUpdate), std::move(onDone), omega,
                dampingRatio);
}

void Animator::startTween(WeakRef<Widget> target, bool hasTarget, std::uint64_t trackKey, float from,
                          float to, int durationMs, Easing easing,
                          std::function<void(float)> onUpdate, std::function<void()> onDone) {
    if (hasTarget && !target.alive()) {
        cancel(trackKey);
        return;
    }
    if (reducedMotion || durationMs <= 0) {
        cancel(trackKey);
        invokeImmediate(target, hasTarget, to, std::move(onUpdate), std::move(onDone));
        return;
    }
    Track track;
    track.instanceId = ++nextInstanceId_;
    track.kind = Kind::Tween;
    track.hasTarget = hasTarget;
    track.target = std::move(target);
    track.startTime = loop_.now();
    track.from = from;
    track.to = to;
    track.durationMs = durationMs;
    track.easing = easing;
    track.onUpdate = std::move(onUpdate);
    track.onDone = std::move(onDone);
    tracks_[trackKey] = std::move(track);
    syncTimer();
}

void Animator::startSpring(WeakRef<Widget> target, bool hasTarget, std::uint64_t trackKey,
                           float from, float to, std::function<void(float)> onUpdate,
                           std::function<void()> onDone, float omega, float dampingRatio) {
    if (hasTarget && !target.alive()) {
        cancel(trackKey);
        return;
    }
    if (reducedMotion) {
        cancel(trackKey);
        invokeImmediate(target, hasTarget, to, std::move(onUpdate), std::move(onDone));
        return;
    }
    const Clock::Time now = loop_.now();
    float startPos = from;
    float startVel = 0.0f;
    if (auto it = tracks_.find(trackKey); it != tracks_.end()) {
        const auto& prev = it->second;
        if (!prev.hasTarget || prev.target.alive()) {
            auto sampled = sampleTrack(prev, now);
            startPos = sampled.value;
            startVel = sampled.velocity;
        }
    }
    SpringSolver solver(startPos, to, startVel, omega, dampingRatio);
    if (solver.isSettled(0.0)) {
        cancel(trackKey);
        invokeImmediate(target, hasTarget, to, std::move(onUpdate), std::move(onDone));
        return;
    }
    Track track;
    track.instanceId = ++nextInstanceId_;
    track.kind = Kind::Spring;
    track.hasTarget = hasTarget;
    track.target = std::move(target);
    track.startTime = now;
    track.from = startPos;
    track.to = to;
    track.springSolver = solver;
    track.onUpdate = std::move(onUpdate);
    track.onDone = std::move(onDone);
    tracks_[trackKey] = std::move(track);
    syncTimer();
}

void Animator::cancel(std::uint64_t trackKey) {
    auto it = tracks_.find(trackKey);
    if (it == tracks_.end()) return;
    Track removed = std::move(it->second);
    tracks_.erase(it);
    syncTimer();
}

void Animator::cancelAll() {
    auto old = std::move(tracks_);
    tracks_.clear();
    syncTimer();
}

void Animator::syncTimer() {
    if (tracks_.empty()) {
        if (timerId_) {
            loop_.cancelTimer(timerId_);
            timerId_ = 0;
        }
        return;
    }
    if (timerId_) return;
    WeakRef<Animator> self(*this);
    timerId_ = loop_.addTimer(kTickIntervalMs, true, [self] {
        self.invoke([](Animator& a) { a.tick(); });
    });
}

void Animator::eraseIfMatch(std::uint64_t key, std::uint64_t instanceId) {
    auto it = tracks_.find(key);
    if (it == tracks_.end() || it->second.instanceId != instanceId) return;
    Track removed = std::move(it->second);
    tracks_.erase(it);
    syncTimer();
}

void Animator::stepTrack(std::uint64_t key, std::uint64_t instanceId, Clock::Time now) {
    auto it = tracks_.find(key);
    if (it == tracks_.end() || it->second.instanceId != instanceId) return;
    if (it->second.hasTarget && !it->second.target.alive()) {
        Track dead = std::move(it->second);
        tracks_.erase(it);
        syncTimer();
        return;
    }
    auto sampled = sampleTrack(it->second, now);
    const bool hasTarget = it->second.hasTarget;
    WeakRef<Widget> target = it->second.target;
    WeakRef<Animator> self(*this);
    if (sampled.done) {
        auto onUpdate = std::move(it->second.onUpdate);
        auto onDone = std::move(it->second.onDone);
        tracks_.erase(it);
        syncTimer();
        invokeImmediate(target, hasTarget, sampled.value, std::move(onUpdate), std::move(onDone));
        return;
    }
    auto onUpdate = it->second.onUpdate;
    callUpdate(target, hasTarget, onUpdate, sampled.value);
    if (!self.alive()) return;
    if (hasTarget && !target.alive()) eraseIfMatch(key, instanceId);
}

void Animator::tick() {
    if (tracks_.empty()) {
        syncTimer();
        return;
    }
    const Clock::Time now = loop_.now();
    std::vector<std::pair<std::uint64_t, std::uint64_t>> snapshot;
    snapshot.reserve(tracks_.size());
    for (const auto& [key, track] : tracks_) snapshot.emplace_back(key, track.instanceId);
    WeakRef<Animator> self(*this);
    for (const auto& [key, id] : snapshot) {
        stepTrack(key, id, now);
        if (!self.alive()) return;
    }
    syncTimer();
}

struct FlipAnimator::DeferScope {
    FlipAnimator& owner;
    CallbackList* prev{};

    DeferScope(FlipAnimator& flip, CallbackList& target) noexcept
        : owner(flip), prev(flip.deferredCallbacks_) {
        if (!owner.deferredCallbacks_) owner.deferredCallbacks_ = &target;
    }
    ~DeferScope() { owner.deferredCallbacks_ = prev; }
    DeferScope(const DeferScope&) = delete;
    DeferScope& operator=(const DeferScope&) = delete;
};

struct FlipAnimator::TrackGuard {
    WeakRef<FlipAnimator> flip;
    NodeId id{};
    std::uint64_t trackKey{};

    TrackGuard(WeakRef<FlipAnimator> f, NodeId n, std::uint64_t k) noexcept
        : flip(std::move(f)), id(n), trackKey(k) {}
    ~TrackGuard() {
        flip.invoke([this](FlipAnimator& f) { f.finishTransition(id, trackKey); });
    }
    TrackGuard(const TrackGuard&) = delete;
    TrackGuard& operator=(const TrackGuard&) = delete;
};

FlipAnimator::FlipAnimator(Animator& animator, float omegaVal, float dampingVal)
    : omega(omegaVal), dampingRatio(dampingVal), animator_(animator) {
}

FlipAnimator::~FlipAnimator() {
    detachLifetime();
    auto old = std::move(active_);
    active_.clear();
    for (const auto& [id, tr] : old) {
        (void)id;
        animator_.cancel(tr.trackKey);
    }
}

void FlipAnimator::invokeCallbacks(CallbackList& callbacks) {
    for (auto& cb : callbacks) {
        if (cb) cb();
    }
}

void FlipAnimator::finishBatch(std::shared_ptr<BatchDone> batch) {
    if (!batch) return;
    if (batch->remaining > 0) --batch->remaining;
    if (batch->remaining == 0 && batch->onDone) {
        auto cb = std::move(batch->onDone);
        if (deferredCallbacks_) {
            deferredCallbacks_->push_back(std::move(cb));
        } else {
            cb();
        }
    }
}

void FlipAnimator::pruneDead() {
    std::vector<Transition> dead;
    for (auto it = active_.begin(); it != active_.end();) {
        if (!it->second.widget.alive()) {
            dead.push_back(std::move(it->second));
            it = active_.erase(it);
        } else {
            ++it;
        }
    }
    for (const auto& tr : dead) animator_.cancel(tr.trackKey);
    for (auto& tr : dead) finishBatch(std::move(tr.batch));
}

void FlipAnimator::capture(Widget& widget) {
    captured_[widget.nodeId()] = {WeakRef<Widget>(widget), visualBounds(widget)};
}

void FlipAnimator::captureChildren(Widget& container) {
    for (auto& child : container.children()) {
        if (child->visible) capture(*child);
    }
}

void FlipAnimator::captureSubtree(Widget& root) {
    capture(root);
    for (auto& child : root.children()) {
        if (child->visible) captureSubtree(*child);
    }
}

void FlipAnimator::clearCaptured() {
    captured_.clear();
}

void FlipAnimator::startTransition(
    NodeId id, Widget& widget, RectF from, RectF to,
    const std::shared_ptr<std::function<void(Widget&, RectF)>>& stepFn,
    const std::shared_ptr<BatchDone>& batch) {
    cancel(widget);
    const std::uint64_t key = allocateFlipTrackKey();
    active_[id] = Transition{key, WeakRef<Widget>(widget), from, to, from, batch};
    ++batch->remaining;
    WeakRef<FlipAnimator> self(*this);
    auto guard = std::make_shared<TrackGuard>(self, id, key);
    animator_.spring(
        WeakRef<Widget>(widget), key, 0.0f, 1.0f,
        [self, id, key, stepFn](float progress) {
            self.invoke([&](FlipAnimator& flip) {
                flip.onTransitionUpdate(id, key, progress, stepFn);
            });
        },
        [self, id, key, guard = std::move(guard)] {
            self.invoke([&](FlipAnimator& flip) { flip.finishTransition(id, key); });
        },
        omega, dampingRatio);
}

void FlipAnimator::onTransitionUpdate(
    NodeId id, std::uint64_t trackKey, float progress,
    const std::shared_ptr<std::function<void(Widget&, RectF)>>& stepFn) {
    auto it = active_.find(id);
    if (it == active_.end() || it->second.trackKey != trackKey) return;
    if (!it->second.widget.alive()) {
        finishTransition(id, trackKey);
        return;
    }
    it->second.current = lerpRect(it->second.from, it->second.to, progress);
    if (!stepFn || !*stepFn) return;
    const RectF rect = it->second.current;
    WeakRef<Widget> target = it->second.widget;
    target.invoke([&](Widget& w) { (*stepFn)(w, rect); });
}

void FlipAnimator::finishTransition(NodeId id, std::uint64_t trackKey) {
    CallbackList deferred;
    {
        DeferScope defer(*this, deferred);
        auto it = active_.find(id);
        if (it == active_.end() || it->second.trackKey != trackKey) return;
        auto batch = std::move(it->second.batch);
        active_.erase(it);
        pruneDead();
        finishBatch(std::move(batch));
    }
    invokeCallbacks(deferred);
}

void FlipAnimator::play(std::function<void(Widget&, RectF)> onStep, std::function<void()> onDone) {
    CallbackList deferred;
    {
        DeferScope defer(*this, deferred);
        pruneDead();
        auto pending = std::move(captured_);
        captured_.clear();
        const bool instant = reducedMotion || animator_.reducedMotion;
        auto stepFn = std::make_shared<std::function<void(Widget&, RectF)>>(std::move(onStep));
        auto batch = std::make_shared<BatchDone>(BatchDone{1, std::move(onDone)});
        CallbackList instantSteps;
        for (auto& [id, snap] : pending) {
            snap.widget.invoke([&](Widget& w) {
                const RectF nextBounds = w.bounds;
                if (!rectsDiffer(snap.bounds, nextBounds)) {
                    cancel(w);
                    return;
                }
                if (instant) {
                    cancel(w);
                    if (*stepFn) {
                        instantSteps.push_back(
                            [stepFn, target = snap.widget, nextBounds]() {
                                target.invoke([&](Widget& live) { (*stepFn)(live, nextBounds); });
                            });
                    }
                    return;
                }
                startTransition(id, w, snap.bounds, nextBounds, stepFn, batch);
            });
        }
        deferredCallbacks_->insert(deferredCallbacks_->end(),
                                   std::make_move_iterator(instantSteps.begin()),
                                   std::make_move_iterator(instantSteps.end()));
        finishBatch(std::move(batch));
    }
    invokeCallbacks(deferred);
}

bool FlipAnimator::isAnimating() const noexcept {
    return activeCount() > 0;
}

bool FlipAnimator::isAnimating(const Widget& widget) const noexcept {
    auto it = active_.find(widget.nodeId());
    return it != active_.end() && it->second.widget.alive();
}

std::size_t FlipAnimator::activeCount() const noexcept {
    std::size_t count = 0;
    for (const auto& [id, tr] : active_) {
        (void)id;
        if (tr.widget.alive()) ++count;
    }
    return count;
}

RectF FlipAnimator::visualBounds(const Widget& widget) const noexcept {
    auto it = active_.find(widget.nodeId());
    if (it != active_.end() && it->second.widget.alive()) return it->second.current;
    return widget.bounds;
}

gfx::Vec2 FlipAnimator::visualOffset(const Widget& widget) const noexcept {
    auto it = active_.find(widget.nodeId());
    if (it == active_.end() || !it->second.widget.alive()) return {0.0f, 0.0f};
    return {it->second.current.x - it->second.to.x, it->second.current.y - it->second.to.y};
}

void FlipAnimator::cancel(const Widget& widget) {
    CallbackList deferred;
    {
        DeferScope defer(*this, deferred);
        std::shared_ptr<BatchDone> batch;
        if (auto it = active_.find(widget.nodeId()); it != active_.end()) {
            const std::uint64_t key = it->second.trackKey;
            batch = std::move(it->second.batch);
            active_.erase(it);
            animator_.cancel(key);
        }
        pruneDead();
        finishBatch(std::move(batch));
    }
    invokeCallbacks(deferred);
}

void FlipAnimator::cancelAll() {
    CallbackList deferred;
    {
        DeferScope defer(*this, deferred);
        auto old = std::move(active_);
        active_.clear();
        for (const auto& [id, tr] : old) {
            (void)id;
            animator_.cancel(tr.trackKey);
        }
        for (auto& [id, tr] : old) {
            (void)id;
            finishBatch(std::move(tr.batch));
        }
    }
    invokeCallbacks(deferred);
}

} // namespace nuski::ui
