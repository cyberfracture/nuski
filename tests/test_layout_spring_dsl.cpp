// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/animation.h>
#include <nuski/ui/dsl.h>
#include <nuski/ui/layout.h>

#include <cmath>
#include <iostream>
#include <limits>
#include <source_location>
#include <stdexcept>
#include <string>
#include <vector>

using namespace nuski;
using namespace nuski::ui;

namespace {

void check(bool ok, std::source_location at = std::source_location::current()) {
    if (!ok) throw std::runtime_error(std::string(at.file_name()) + ":" + std::to_string(at.line()));
}

bool near(float a, float b, float eps = 0.05f) {
    return std::abs(a - b) <= eps;
}

struct Scene {
    gfx::DrawList list;
    UiContext c;
    OverlayStack root;
    explicit Scene(gfx::FontFace face) : c(std::move(face)) { root.role = SemanticRole::Window; }
    void frame(float w = 480, float h = 320, float scale = 1) { c.RenderFrame(root, list, w, h, scale); }
    bool send(const window::InputEvent& e) { return c.dispatch(root, e); }
    void click(const Widget& w) {
        auto b = w.bounds;
        float cx = b.x + b.width * 0.5f;
        float cy = b.y + b.height * 0.5f;
        send(PointerButtonEvent{cx, cy, MouseButton::Left, true});
        send(PointerButtonEvent{cx, cy, MouseButton::Left, false});
    }
};

double springOdeResidual(const SpringSolver& solver, double t) {
    constexpr double h = 5e-4;
    const auto stM = solver.evaluate(t - h);
    const auto st0 = solver.evaluate(t);
    const auto stP = solver.evaluate(t + h);
    const double dx = (double(stP.position) - double(stM.position)) / (2.0 * h);
    const double ddx = (double(stP.velocity) - double(stM.velocity)) / (2.0 * h);
    const double w = double(solver.omega());
    const double z = double(solver.dampingRatio());
    const double disp = double(st0.position) - double(solver.target());
    const double vel = double(st0.velocity);
    const double velScale = std::abs(vel) + w * std::abs(disp) + 1.0;
    const double odeScale = std::abs(ddx) + 2.0 * z * w * std::abs(vel) + w * w * std::abs(disp) + 1.0;
    const double velErr = std::abs(dx - vel) / velScale;
    const double odeErr = std::abs(ddx + 2.0 * z * w * vel + w * w * disp) / odeScale;
    return std::max(velErr, odeErr);
}

void advanceUntilIdle(HeadlessEventLoop& loop, Animator& anim, int maxSteps = 300) {
    for (int i = 0; i < maxSteps && anim.hasActive(); ++i) {
        loop.advance(Clock::Time(16));
        loop.run();
    }
}

void testGrid2dRowsColsAndGaps(gfx::FontFace face) {
    Scene s(face);
    auto& grid = s.root.emplace<GridBox>(
        std::vector<GridTrack>{GridTrack::fixed(80), GridTrack::automatic(), GridTrack::fr(1)},
        std::vector<GridTrack>{GridTrack::fixed(40), GridTrack::fr(1), GridTrack::fixed(30)},
        12.f, 8.f);
    auto& c00 = grid.emplace<Widget>();
    auto& c01 = grid.emplace<Widget>();
    auto& c02 = grid.emplace<Widget>();
    auto& c10 = grid.emplace<Widget>();
    auto& c11 = grid.emplace<Widget>();
    auto& c12 = grid.emplace<Widget>();
    auto& c20 = grid.emplace<Widget>();
    c01.preferred = {60, 20};
    c11.preferred = {50, 20};
    s.frame(300, 200);
    // Cols: 80 + 8 + 60 + 8 + 144 = 300. Rows: 40 + 12 + 106 + 12 + 30 = 200.
    check(near(c00.bounds.x, 0.f));
    check(near(c00.bounds.width, 80.f));
    check(near(c00.bounds.height, 40.f));
    check(near(c01.bounds.x, 88.f));
    check(near(c01.bounds.width, 60.f));
    check(near(c02.bounds.x, 156.f));
    check(near(c02.bounds.width, 144.f));
    check(near(c10.bounds.y, 52.f));
    check(near(c10.bounds.height, 106.f));
    check(near(c12.bounds.x, 156.f));
    check(near(c20.bounds.y, 170.f));
    check(near(c20.bounds.height, 30.f));
    // Verify setColumns / setRows invalidates and recomputes tracks.
    grid.setColumns({GridTrack::fr(1), GridTrack::fr(1), GridTrack::fr(1)});
    grid.setRows({GridTrack::fixed(50), GridTrack::fixed(50), GridTrack::fixed(50)});
    s.frame(316, 200);
    check(near(c00.bounds.width, 100.f));
    check(near(c01.bounds.width, 100.f));
    check(near(c10.bounds.y, 62.f));
    check(near(c10.bounds.height, 50.f));
}

void testGridMinMaxAndConstrainedFr(gfx::FontFace face) {
    Scene s(face);
    auto& mm = s.root.emplace<GridBox>(
        std::vector<GridTrack>{GridTrack::MinMax(100.f, 180.f, false)}, 0.f);
    auto& item = mm.emplace<Widget>();
    item.preferred = {50, 20};
    s.frame(80, 60);
    check(near(item.bounds.width, 100.f));
    s.frame(140, 60);
    check(near(item.bounds.width, 140.f));
    s.frame(300, 60);
    check(near(item.bounds.width, 180.f));

    // Cascading iterative constrained-Fr freezing across 2 passes:
    // Pass 1: unit=100 -> col0 frozen at 120; Pass 2: unit=90 -> col1 frozen at 95;
    // Pass 3: col2 receives remaining 85. Sum = 300 with zero overflow.
    Scene frScene(face);
    auto& grid = frScene.root.emplace<GridBox>(
        std::vector<GridTrack>{GridTrack::MinMax(120.f, 1.f, true),
                               GridTrack::MinMax(95.f, 1.f, true),
                               GridTrack::fr(1.f)},
        0.f);
    auto& a = grid.emplace<Widget>();
    auto& b = grid.emplace<Widget>();
    auto& c = grid.emplace<Widget>();
    frScene.frame(300, 60);
    check(near(a.bounds.width, 120.f));
    check(near(b.bounds.width, 95.f));
    check(near(c.bounds.width, 85.f));
    check(near(c.bounds.right(), 300.f));
}

void testGridSpansAndAutoPlacement(gfx::FontFace face) {
    Scene s(face);
    auto& grid = s.root.emplace<GridBox>(
        std::vector<GridTrack>{GridTrack::fixed(50), GridTrack::fixed(60), GridTrack::fixed(70)},
        std::vector<GridTrack>{GridTrack::fixed(30), GridTrack::fixed(40), GridTrack::fixed(25)},
        10.f, 5.f);
    auto& hero = grid.emplace<Widget>();
    grid.setPlacement(hero, GridPlacement{0, 0, 2, 2, {}});
    auto& a0 = grid.emplace<Widget>();
    auto& a1 = grid.emplace<Widget>();
    auto& a2 = grid.emplace<Widget>();
    auto& a3 = grid.emplace<Widget>();
    s.frame(300, 200);

    check(near(hero.bounds.x, 0.f));
    check(near(hero.bounds.y, 0.f));
    check(near(hero.bounds.width, 115.f));
    check(near(hero.bounds.height, 80.f));
    check(near(a0.bounds.x, 120.f));
    check(near(a0.bounds.y, 0.f));
    check(near(a1.bounds.x, 120.f));
    check(near(a1.bounds.y, 40.f));
    check(near(a2.bounds.x, 0.f));
    check(near(a2.bounds.y, 90.f));
    check(near(a3.bounds.x, 55.f));
    check(near(a3.bounds.y, 90.f));
}

void testGridSpanningAutoDistribution(gfx::FontFace face) {
    Scene s(face);
    auto& grid = s.root.emplace<GridBox>(
        std::vector<GridTrack>{GridTrack::automatic(), GridTrack::automatic()}, 10.f);
    auto& c0 = grid.emplace<Widget>();
    auto& c1 = grid.emplace<Widget>();
    auto& span = grid.emplace<Widget>();
    c0.preferred = {40, 20};
    c1.preferred = {20, 20};
    span.preferred = {130, 20};
    grid.setPlacement(span, GridPlacement{1, 0, 1, 2, {}});
    s.frame(300, 200);
    // Single items set widths {40, 20}. Span needs 130 vs 40+20+10=70 -> deficit 60 -> +30/+30.
    check(near(c0.bounds.width, 70.f));
    check(near(c1.bounds.width, 50.f));
    check(near(span.bounds.width, 130.f));

    // Spanning tall item across 2 Auto rows + capped MinMax column deficit distribution.
    Scene s2(face);
    auto& g2 = s2.root.emplace<GridBox>(
        std::vector<GridTrack>{GridTrack::MinMax(20.f, 50.f, false), GridTrack::automatic()}, 10.f);
    auto& left = g2.emplace<Widget>();
    auto& right = g2.emplace<Widget>();
    auto& wide = g2.emplace<Widget>();
    left.preferred = {30, 20};
    right.preferred = {20, 20};
    wide.preferred = {140, 20};
    g2.setPlacement(wide, GridPlacement{1, 0, 1, 2, {}});
    s2.frame(200, 200);
    check(near(left.bounds.width, 50.f));
    check(near(right.bounds.width, 80.f));
    check(near(wide.bounds.width, 140.f));
}

void testGridNamedAreasAndRtl(gfx::FontFace face) {
    Scene s(face);
    auto& grid = s.root.emplace<GridBox>(
        std::vector<GridTrack>{GridTrack::fixed(80), GridTrack::fr(1), GridTrack::fixed(60)},
        std::vector<GridTrack>{GridTrack::fixed(40), GridTrack::fr(1), GridTrack::fixed(30)},
        10.f, 10.f);
    grid.setAreas({
        "header header header",
        "nav    main   aside",
        "footer footer .",
    });
    auto& header = grid.emplace<Widget>();
    auto& nav = grid.emplace<Widget>();
    auto& mainPane = grid.emplace<Widget>();
    auto& aside = grid.emplace<Widget>();
    auto& footer = grid.emplace<Widget>();
    grid.setPlacement(header, GridPlacement{.areaName = "header"});
    grid.setPlacement(nav, GridPlacement{.areaName = "nav"});
    grid.setPlacement(mainPane, GridPlacement{.areaName = "main"});
    grid.setPlacement(aside, GridPlacement{.areaName = "aside"});
    grid.setPlacement(footer, GridPlacement{.areaName = "footer"});

    s.frame(360, 260);
    check(near(header.bounds.x, 0.f));
    check(near(header.bounds.width, 360.f));
    check(near(nav.bounds.x, 0.f));
    check(near(nav.bounds.width, 80.f));
    check(near(mainPane.bounds.x, 90.f));
    check(near(mainPane.bounds.width, 200.f));
    check(near(mainPane.bounds.height, 170.f));
    check(near(aside.bounds.x, 300.f));
    check(near(footer.bounds.x, 0.f));
    check(near(footer.bounds.width, 290.f));
    check(near(footer.bounds.y, 230.f));

    // Mirror logical start/end columns under RTL via resolvedDirection().
    grid.layoutDirection = LayoutDirection::Rtl;
    s.frame(360, 260);
    check(near(header.bounds.x, 0.f));
    check(near(header.bounds.width, 360.f));
    check(near(nav.bounds.x, 280.f));
    check(near(mainPane.bounds.x, 70.f));
    check(near(aside.bounds.x, 0.f));
    check(near(footer.bounds.x, 70.f));
    check(near(footer.bounds.width, 290.f));

    // Inherited RTL from UiContext::baseDirection also mirrors cleanly.
    grid.layoutDirection = LayoutDirection::Inherit;
    s.c.baseDirection = LayoutDirection::Rtl;
    s.frame(360, 260);
    check(near(nav.bounds.x, 280.f));
    check(near(aside.bounds.x, 0.f));
}

void testContainerQueryBox(gfx::FontFace face) {
    Scene s(face);
    auto& cq = s.root.emplace<ContainerQueryBox>();
    float lastW = -1.f;
    float lastH = -1.f;
    int callbackCount = 0;
    cq.onBreakpoint = [&](float w, float h) {
        lastW = w;
        lastH = h;
        ++callbackCount;
    };
    auto compactPtr = std::make_unique<Label>("Compact");
    // Huge preferred width must NEVER cyclically trigger the wide breakpoint!
    compactPtr->preferred = {2000.f, 40.f};
    auto& compact = cq.addBreakpoint(0.f, std::move(compactPtr), 0.f, "compact");
    auto& medium = cq.addBreakpoint(500.f, std::make_unique<Label>("Medium"), 0.f, "medium");
    auto& wide = cq.addBreakpoint(900.f, std::make_unique<Label>("Wide"), 0.f, "wide");

    s.frame(320, 200);
    check(cq.activeIndex() == 0);
    check(cq.activeBreakpointName() == "compact");
    check(compact.visible);
    check(!medium.visible);
    check(!wide.visible);
    check(near(lastW, 320.f));
    check(near(lastH, 200.f));
    check(callbackCount == 1);

    s.frame(640, 240);
    check(cq.activeIndex() == 1);
    check(cq.activeBreakpointName() == "medium");
    check(!compact.visible);
    check(medium.visible);
    check(near(lastW, 640.f));
    check(near(lastH, 240.f));

    s.frame(1024, 240);
    check(cq.activeIndex() == 2);
    check(cq.activeBreakpointName() == "wide");
    check(wide.visible);
    check(!medium.visible);
    check(near(lastW, 1024.f));
}

void testGridUnboundedFrMeasure(gfx::FontFace face) {
    constexpr float inf = std::numeric_limits<float>::infinity();
    Scene s(face);
    auto& grid = s.root.emplace<GridBox>(
        std::vector<GridTrack>{GridTrack::fr(1.f), GridTrack::fr(2.f)}, 10.f);
    auto& left = grid.emplace<Widget>();
    auto& right = grid.emplace<Widget>();
    left.preferred = {60.f, 20.f};
    right.preferred = {80.f, 20.f};

    // Unbounded measure must size pure-Fr tracks from children: unit = max(60/1, 80/2) = 60.
    // Width = 60 + 10 + 120 = 190, height = 20.
    const SizeF measured = grid.measure(inf, 40.f);
    check(near(measured.width, 190.f));
    check(near(measured.height, 20.f));
    check(near(grid.columnWidths()[0], 60.f));
    check(near(grid.columnWidths()[1], 120.f));

    // Subsequent definite layout must still expand Fr tracks to the definite container width.
    s.frame(310.f, 40.f);
    check(near(left.bounds.width, 100.f));
    check(near(right.bounds.width, 200.f));

    // MinMax(minPx, fr, true) honors minSize floor and spanning items across pure-Fr tracks.
    Scene s2(face);
    auto& mm = s2.root.emplace<GridBox>(
        std::vector<GridTrack>{GridTrack::MinMax(100.f, 1.f, true), GridTrack::fr(1.f)},
        std::vector<GridTrack>{GridTrack::fr(1.f), GridTrack::fr(1.f)}, 6.f, 10.f);
    auto& a = mm.emplace<Widget>();
    auto& b = mm.emplace<Widget>();
    auto& span = mm.emplace<Widget>();
    a.preferred = {40.f, 18.f};
    b.preferred = {50.f, 30.f};
    span.preferred = {210.f, 25.f};
    mm.setPlacement(span, GridPlacement{1, 0, 1, 2, {}});
    // Span needs 210 across 1fr+1fr+10 -> childNeed=200 -> unit=100 -> cols {100, 100} -> 210.
    // Rows: row0 max 30, row1 25 -> unit=30 -> rows {30, 30} -> 66.
    const SizeF unbounded2d = mm.measure(inf, inf);
    check(near(unbounded2d.width, 210.f));
    check(near(unbounded2d.height, 66.f));
}

void testContainerQueryIndefiniteMeasureAndClamp(gfx::FontFace face) {
    constexpr float inf = std::numeric_limits<float>::infinity();
    Scene s(face);
    auto& cq = s.root.emplace<ContainerQueryBox>();
    int callbacks = 0;
    cq.onBreakpoint = [&](float, float) { ++callbacks; };

    auto compactPtr = std::make_unique<Widget>();
    auto mediumPtr = std::make_unique<Widget>();
    auto widePtr = std::make_unique<Widget>();
    compactPtr->preferred = {120.f, 30.f};
    mediumPtr->preferred = {400.f, 50.f};
    widePtr->preferred = {800.f, 80.f};
    auto& compact = cq.addBreakpoint(0.f, std::move(compactPtr), 0.f, "compact");
    auto& medium = cq.addBreakpoint(500.f, std::move(mediumPtr), 0.f, "medium");
    auto& wide = cq.addBreakpoint(900.f, std::move(widePtr), 0.f, "wide");

    // Indefinite measure before any definite width must lock visibility to activeIndex_ (0).
    const SizeF beforeDefinite = cq.measure(inf, 200.f);
    check(compact.visible);
    check(!medium.visible);
    check(!wide.visible);
    check(near(beforeDefinite.width, 120.f));
    check(near(beforeDefinite.height, 30.f));
    check(callbacks == 0);

    // After definite selection (medium), indefinite measure preserves activeIndex_ (1).
    s.frame(640.f, 200.f);
    check(cq.activeIndex() == 1);
    check(callbacks == 1);
    const SizeF afterDefinite = cq.measure(inf, 200.f);
    check(!compact.visible);
    check(medium.visible);
    check(!wide.visible);
    check(near(afterDefinite.width, 400.f));
    check(near(afterDefinite.height, 50.f));
    check(callbacks == 1);

    // Out-of-bounds childIndex and selector results must clamp to valid child bounds.
    cq.setBreakpoints({ContainerBreakpoint{0.f, 0.f, inf, inf, 42, "clamped"}});
    s.frame(300.f, 200.f);
    check(cq.activeIndex() == 2);
    check(wide.visible);
    check(!compact.visible);
    check(!medium.visible);

    cq.selector = [](float, float) -> std::size_t { return 99; };
    s.frame(320.f, 200.f);
    check(cq.activeIndex() == 2);
    check(wide.visible);
    check(!compact.visible);
    check(!medium.visible);
}

void testSpringSolverThreeRegimes(gfx::FontFace) {
    // 1. Underdamped (zeta = 0.35): genuine overshoot + exact ODE residual.
    SpringSolver under(0.f, 100.f, 0.f, 20.f, 0.35f);
    check(under.regime() == SpringSolver::Regime::Underdamped);
    const double wd = 20.0 * std::sqrt(1.0 - 0.35 * 0.35);
    const double tPeak = 3.141592653589793 / wd;
    check(under.evaluate(tPeak).position > 115.f);
    check(springOdeResidual(under, 0.05) < 1e-3);
    check(springOdeResidual(under, 0.15) < 1e-3);
    check(under.isSettled(2.5));
    check(near(under.evaluate(2.5).position, 100.f, 0.01f));

    // 2. Critically damped (|zeta - 1| < 1e-4): zero overshoot + exact ODE residual.
    SpringSolver crit(0.f, 100.f, 0.f, 20.f, 1.0f);
    check(crit.regime() == SpringSolver::Regime::CriticallyDamped);
    check(SpringSolver(0.f, 100.f, 0.f, 20.f, 0.99995f).regime() ==
          SpringSolver::Regime::CriticallyDamped);
    check(SpringSolver(0.f, 100.f, 0.f, 20.f, 1.00005f).regime() ==
          SpringSolver::Regime::CriticallyDamped);
    for (int i = 1; i <= 40; ++i) {
        auto st = crit.evaluate(double(i) * 0.02);
        check(st.position >= 0.f);
        check(st.position <= 100.01f);
    }
    check(springOdeResidual(crit, 0.08) < 1e-3);

    // 3. Overdamped (zeta = 2.0): monotonic, zero overshoot, slower than critical.
    SpringSolver over(0.f, 100.f, 0.f, 20.f, 2.0f);
    check(over.regime() == SpringSolver::Regime::Overdamped);
    float prevPos = 0.f;
    for (int i = 1; i <= 40; ++i) {
        float pos = over.evaluate(double(i) * 0.02).position;
        check(pos >= prevPos - 1e-4f);
        check(pos <= 100.01f);
        prevPos = pos;
    }
    check(over.evaluate(0.15).position < crit.evaluate(0.15).position);
    check(springOdeResidual(over, 0.10) < 1e-3);
    check(over.isSettled(3.0));
}

void testSpringRetargetAndAnimator(gfx::FontFace) {
    // Velocity-preserving retargeting on SpringSolver directly.
    SpringSolver solver(0.f, 100.f, 0.f, 20.f, 0.5f);
    auto before = solver.evaluate(0.06);
    check(before.velocity > 200.f);
    solver.retarget(0.06, 0.f);
    auto atZero = solver.evaluate(0.0);
    check(near(atZero.position, before.position, 0.01f));
    check(near(atZero.velocity, before.velocity, 0.05f));
    // Positive momentum carries position briefly forward before reversing toward 0.
    check(solver.evaluate(0.005).position > before.position);
    check(solver.isSettled(2.5));

    // Animator::spring across underdamped and overdamped dampingRatio + retargeting.
    HeadlessEventLoop loop;
    Animator anim(loop);
    float maxUnder = 0.f;
    float lastUnder = 0.f;
    int underDone = 0;
    anim.spring(100, 0.f, 100.f,
                [&](float v) {
                    lastUnder = v;
                    maxUnder = std::max(maxUnder, v);
                },
                [&] { ++underDone; }, 20.f, 0.35f);
    advanceUntilIdle(loop, anim, 300);
    check(maxUnder > 110.f);
    check(near(lastUnder, 100.f));
    check(underDone == 1);

    float lastOver = 0.f;
    int overDone = 0;
    anim.spring(101, 0.f, 100.f, [&](float v) { lastOver = v; }, [&] { ++overDone; }, 20.f, 2.0f);
    loop.advance(Clock::Time(64));
    loop.run();
    const float midOver = lastOver;
    check(midOver > 5.f);
    check(midOver < 95.f);
    anim.spring(101, -500.f, 30.f, [&](float v) { lastOver = v; }, [&] { ++overDone; }, 20.f, 2.0f);
    advanceUntilIdle(loop, anim, 400);
    check(near(lastOver, 30.f));
    check(overDone == 1);
    check(loop.activeTimerCount() == 0);
}

void testFlipAnimatorNormalAndReducedMotion(gfx::FontFace face) {
    HeadlessEventLoop loop;
    Animator anim(loop);
    FlipAnimator flip(anim, 24.f, 1.0f);
    Scene s(face);
    auto& box = s.root.emplace<FlexBox>(Direction::Column, 10.f);
    auto& a = box.emplace<Widget>();
    auto& b = box.emplace<Widget>();
    a.preferred = {100, 40};
    b.preferred = {100, 40};
    s.frame(300, 200);
    check(near(a.bounds.y, 0.f));
    check(near(b.bounds.y, 50.f));

    // Normal FLIP transition after reordering children.
    flip.captureChildren(box);
    auto taken = box.take(a);
    box.add(std::move(taken));
    s.frame(300, 200);
    check(near(b.bounds.y, 0.f));
    check(near(a.bounds.y, 50.f));

    int stepCalls = 0;
    int doneCalls = 0;
    flip.play([&](Widget&, RectF) { ++stepCalls; }, [&] { ++doneCalls; });
    check(flip.isAnimating());
    check(flip.activeCount() == 2);
    check(near(flip.visualOffset(a).y, -50.f));
    check(near(flip.visualOffset(b).y, 50.f));
    check(near(flip.visualBounds(a).y, 0.f));

    loop.advance(Clock::Time(48));
    loop.run();
    check(stepCalls > 0);
    check(doneCalls == 0);
    check(flip.visualBounds(a).y > 5.f);
    check(flip.visualBounds(a).y < 45.f);
    check(flip.visualBounds(b).y > 5.f);
    check(flip.visualBounds(b).y < 45.f);

    advanceUntilIdle(loop, anim, 200);
    check(!flip.isAnimating());
    check(near(flip.visualOffset(a).y, 0.f));
    check(near(flip.visualBounds(a).y, 50.f));
    check(doneCalls == 1);
    check(loop.activeTimerCount() == 0);

    // Reduced motion snaps immediately with zero scheduled timers.
    flip.reducedMotion = true;
    flip.captureChildren(box);
    auto takenB = box.take(b);
    box.add(std::move(takenB));
    s.frame(300, 200);
    int reducedSteps = 0;
    flip.play([&](Widget&, RectF) { ++reducedSteps; }, [&] { ++doneCalls; });
    check(!flip.isAnimating());
    check(reducedSteps == 2);
    check(doneCalls == 2);
    check(near(flip.visualOffset(a).y, 0.f));
    check(loop.activeTimerCount() == 0);
}

void testFlipAnimatorCancelAndReplay(gfx::FontFace face) {
    HeadlessEventLoop loop;
    Animator anim(loop);
    FlipAnimator flip(anim, 24.f, 1.0f);
    Scene s(face);
    auto& box = s.root.emplace<FlexBox>(Direction::Column, 10.f);
    auto& a = box.emplace<Widget>();
    auto& b = box.emplace<Widget>();
    a.preferred = {100.f, 40.f};
    b.preferred = {100.f, 40.f};
    s.frame(300.f, 200.f);

    // Individual cancel() must decrement BatchDone and fire onDone once the last item cancels.
    flip.captureChildren(box);
    box.add(box.take(a));
    s.frame(300.f, 200.f);
    int cancelDone = 0;
    flip.play({}, [&] { ++cancelDone; });
    check(flip.activeCount() == 2);
    flip.cancel(a);
    check(flip.activeCount() == 1);
    check(cancelDone == 0);
    flip.cancel(b);
    check(!flip.isAnimating());
    check(cancelDone == 1);
    check(loop.activeTimerCount() == 0);

    // cancelAll() must also complete the active batch cleanly.
    flip.captureChildren(box);
    box.add(box.take(b));
    s.frame(300.f, 200.f);
    int cancelAllDone = 0;
    flip.play({}, [&] { ++cancelAllDone; });
    check(flip.activeCount() == 2);
    flip.cancelAll();
    check(!flip.isAnimating());
    check(cancelAllDone == 1);
    check(loop.activeTimerCount() == 0);

    // Replay mid-flight must complete the superseded batch and then complete the new batch.
    flip.captureChildren(box);
    box.add(box.take(a));
    s.frame(300.f, 200.f);
    int firstDone = 0;
    int secondDone = 0;
    flip.play({}, [&] { ++firstDone; });
    loop.advance(Clock::Time(32));
    loop.run();
    check(firstDone == 0);
    flip.captureChildren(box);
    box.add(box.take(b));
    s.frame(300.f, 200.f);
    flip.play({}, [&] { ++secondDone; });
    check(firstDone == 1);
    check(secondDone == 0);
    check(flip.activeCount() == 2);
    advanceUntilIdle(loop, anim, 200);
    check(secondDone == 1);
    check(!flip.isAnimating());
    check(loop.activeTimerCount() == 0);
}

void testFlipAnimatorWidgetDestruction(gfx::FontFace face) {
    HeadlessEventLoop loop;
    Animator anim(loop);
    FlipAnimator flip(anim, 24.f, 1.0f);
    Scene s(face);
    auto& box = s.root.emplace<FlexBox>(Direction::Column, 10.f);
    auto& a = box.emplace<Widget>();
    auto& b = box.emplace<Widget>();
    a.preferred = {100.f, 40.f};
    b.preferred = {100.f, 40.f};
    s.frame(300.f, 200.f);

    // Destroy 1 of 2 animating widgets mid-flight: batch must still complete cleanly.
    flip.captureChildren(box);
    box.add(box.take(a));
    s.frame(300.f, 200.f);
    int partialDone = 0;
    flip.play({}, [&] { ++partialDone; });
    check(flip.activeCount() == 2);
    {
        auto dead = box.take(a);
    }
    advanceUntilIdle(loop, anim, 200);
    check(partialDone == 1);
    check(!flip.isAnimating());
    check(flip.activeCount() == 0);
    check(loop.activeTimerCount() == 0);

    // Destroy the sole animating widget mid-flight: tick prunes dead WeakRef and fires onDone.
    auto& c = box.emplace<Widget>();
    c.preferred = {100.f, 40.f};
    s.frame(300.f, 200.f);
    flip.capture(c);
    box.add(box.take(b));
    s.frame(300.f, 200.f);
    int soloDone = 0;
    flip.play({}, [&] { ++soloDone; });
    check(flip.activeCount() == 1);
    {
        auto dead = box.take(c);
    }
    loop.advance(Clock::Time(16));
    loop.run();
    check(soloDone == 1);
    check(!flip.isAnimating());
    check(flip.activeCount() == 0);
    check(loop.activeTimerCount() == 0);
}

void testDslBuildersAndFluentSetters(gfx::FontFace face) {
    Scene s(face);
    int clicks = 0;
    int lazyFalseCalls = 0;
    Button* actionBtn = nullptr;

    auto tree = dsl::col(
        dsl::row(
            dsl::label("Hello").id("greeting"),
            dsl::spacer(),
            dsl::button("Run", ButtonVariant::Primary).id("run").ref(actionBtn).onClick([&] {
                ++clicks;
            })
        ).gap(8.f).padding(4.f),
        dsl::panel(
            dsl::grid({GridTrack::fixed(100), GridTrack::fr(1)},
                      {GridTrack::fixed(30), GridTrack::fixed(30)},
                      dsl::label("Head").id("g_head").area("head"),
                      dsl::label("Left").id("g_left").area("left"),
                      dsl::label("Main").id("g_main").area("main"))
                .areas({"head head", "left main"})
                .gap(4.f, 6.f)
        ).padding(6.f).grow(1.f),
        dsl::when(true, dsl::label("Shown").id("shown")),
        dsl::when(false, [&] {
            ++lazyFalseCalls;
            return dsl::label("Hidden").id("hidden");
        })
    ).id("root_col").gap(10.f).padding(8.f);

    s.root.add(std::move(tree));
    s.frame(400, 240);

    check(lazyFalseCalls == 0);
    check(s.root.find("greeting") != nullptr);
    check(s.root.find("shown") != nullptr);
    check(s.root.find("hidden") == nullptr);
    check(actionBtn != nullptr);
    s.click(*actionBtn);
    check(clicks == 1);

    Widget* gHead = s.root.find("g_head");
    Widget* gLeft = s.root.find("g_left");
    Widget* gMain = s.root.find("g_main");
    check(gHead != nullptr);
    check(gLeft != nullptr);
    check(gMain != nullptr);
    check(near(gLeft->bounds.width, 100.f));
    check(gMain->bounds.x > gLeft->bounds.right());
    check(near(gHead->bounds.width, gMain->bounds.right() - gLeft->bounds.x));
}

void testDslReactiveBindings(gfx::FontFace face) {
    Scene s(face);
    Observable<std::string> title("Alpha");
    auto banner = makeComputed([&] { return "Title: " + title.get(); }, title);
    Observable<bool> enabled(false);
    Observable<std::string> query("init");
    Observable<float> gain(0.25f);

    Label* titleLbl = nullptr;
    Label* bannerLbl = nullptr;
    CheckBox* cb = nullptr;
    ToggleSwitch* sw = nullptr;
    LineEdit* ed = nullptr;
    Slider* sl = nullptr;

    s.root.add(dsl::col(
        dsl::label().ref(titleLbl).bind(title),
        dsl::label().ref(bannerLbl).bind(banner),
        dsl::checkbox("Enable").ref(cb).bind(enabled),
        dsl::toggle("Toggle").ref(sw).bind(enabled),
        dsl::input().placeholder("Search").ref(ed).bind(query),
        dsl::slider(0.f, 1.f, 0.f).ref(sl).bind(gain)
    ).gap(6.f));

    s.frame(320, 260);
    check(titleLbl->accessibleName == "Alpha");
    check(bannerLbl->accessibleName == "Title: Alpha");
    check(!cb->states.checked);
    check(!sw->states.checked);
    check(ed->text() == "init");
    check(near(sl->value(), 0.25f));

    title.set("Beta");
    check(titleLbl->accessibleName == "Beta");
    check(bannerLbl->accessibleName == "Title: Beta");

    // Two-way CheckBox -> Observable -> ToggleSwitch sync.
    s.click(*cb);
    check(enabled.get());
    check(sw->states.checked);

    // Two-way LineEdit & Slider updates.
    ed->setText("updated");
    check(query.get() == "updated");
    query.set("from_model");
    check(ed->text() == "from_model");

    sl->setValue(0.75f);
    check(near(gain.get(), 0.75f));
    gain.set(0.5f);
    check(near(sl->value(), 0.5f));
}

struct TodoItem {
    std::string id;
    std::string title;
    bool operator==(const TodoItem&) const = default;
};

void testDslForEachKeyedReconciliation(gfx::FontFace face) {
    Scene s(face);
    std::vector<std::string> tags{"One", "Two", "Three"};
    FlexBox* tagRow = nullptr;
    s.root.add(dsl::row(
        dsl::forEach(tags, [](const std::string& t) { return dsl::label(t); })
    ).ref(tagRow));
    check(tagRow->children().size() == 3);

    Observable<std::vector<TodoItem>> todos({
        {"a", "Alpha"},
        {"b", "Beta"},
        {"c", "Gamma"},
    });
    int createCount = 0;
    int updateCount = 0;
    FlexBox* listBox = nullptr;
    s.root.add(dsl::forEach(
        todos,
        [](const TodoItem& item) { return item.id; },
        [&](const TodoItem& item) {
            ++createCount;
            return dsl::label(item.title).id("todo/" + item.id);
        },
        [&](Label& lbl, const TodoItem& item) {
            ++updateCount;
            lbl.accessibleName = item.title;
        }
    ).gap(4.f).ref(listBox));

    s.frame(300, 200);
    check(createCount == 3);
    check(listBox->children().size() == 3);
    Widget* ptrA = listBox->children()[0].get();
    Widget* ptrB = listBox->children()[1].get();
    Widget* ptrC = listBox->children()[2].get();
    const NodeId idA = ptrA->nodeId();
    const NodeId idC = ptrC->nodeId();
    WeakRef<Widget> refB(*ptrB);

    // Reorder + update + delete B + insert D: surviving A and C MUST retain exact pointer & NodeId.
    todos.set({
        {"c", "Gamma2"},
        {"a", "Alpha2"},
        {"d", "Delta"},
    });
    check(createCount == 4);
    check(updateCount == 2);
    check(listBox->children().size() == 3);
    check(listBox->children()[0].get() == ptrC);
    check(listBox->children()[0]->nodeId() == idC);
    check(listBox->children()[0]->accessibleName == "Gamma2");
    check(listBox->children()[1].get() == ptrA);
    check(listBox->children()[1]->nodeId() == idA);
    check(listBox->children()[1]->accessibleName == "Alpha2");
    check(listBox->children()[2]->accessibleName == "Delta");
    check(!refB.alive());

    // Same-order in-place update: zero new creations, pointers unchanged.
    todos.set({
        {"c", "Gamma3"},
        {"a", "Alpha3"},
        {"d", "Delta3"},
    });
    check(createCount == 4);
    check(listBox->children()[0].get() == ptrC);
    check(listBox->children()[0]->accessibleName == "Gamma3");
    check(listBox->children()[2]->accessibleName == "Delta3");
}

void testFlipAnimatorReentrantOnDoneReset(gfx::FontFace face) {
    HeadlessEventLoop loop;
    Animator anim(loop);
    Scene s(face);
    auto& box = s.root.emplace<FlexBox>(Direction::Column, 10.f);
    auto& a = box.emplace<Widget>();
    auto& b = box.emplace<Widget>();
    a.preferred = {100.f, 40.f};
    b.preferred = {100.f, 40.f};
    s.frame(300.f, 200.f);

    // Reentrant onDone resetting unique_ptr<FlipAnimator> during play() replay.
    auto flip = std::make_unique<FlipAnimator>(anim, 24.f, 1.0f);
    flip->captureChildren(box);
    box.add(box.take(a));
    s.frame(300.f, 200.f);
    int firstDone = 0;
    int secondDone = 0;
    flip->play({}, [&] {
        ++firstDone;
        flip.reset();
    });
    loop.advance(Clock::Time(32));
    loop.run();
    check(firstDone == 0);
    check(flip != nullptr);
    flip->captureChildren(box);
    box.add(box.take(b));
    s.frame(300.f, 200.f);
    flip->play({}, [&] { ++secondDone; });
    check(firstDone == 1);
    check(flip == nullptr);
    check(secondDone == 0);
    check(loop.activeTimerCount() == 0);

    // Reentrant onDone resetting unique_ptr<FlipAnimator> during standalone cancel().
    flip = std::make_unique<FlipAnimator>(anim, 24.f, 1.0f);
    flip->captureChildren(box);
    box.add(box.take(a));
    s.frame(300.f, 200.f);
    int cancelDone = 0;
    flip->play({}, [&] {
        ++cancelDone;
        flip.reset();
    });
    flip->cancel(a);
    check(cancelDone == 0);
    check(flip != nullptr);
    flip->cancel(b);
    check(cancelDone == 1);
    check(flip == nullptr);
    check(loop.activeTimerCount() == 0);

    // Reentrant onDone resetting unique_ptr<FlipAnimator> during cancelAll().
    flip = std::make_unique<FlipAnimator>(anim, 24.f, 1.0f);
    flip->captureChildren(box);
    box.add(box.take(b));
    s.frame(300.f, 200.f);
    int cancelAllDone = 0;
    flip->play({}, [&] {
        ++cancelAllDone;
        flip.reset();
    });
    flip->cancelAll();
    check(cancelAllDone == 1);
    check(flip == nullptr);
    check(loop.activeTimerCount() == 0);
}

void testDslForEachExternalDestroyAndTake(gfx::FontFace face) {
    Scene s(face);
    Observable<std::vector<TodoItem>> todos({
        {"a", "Alpha"},
        {"b", "Beta"},
        {"c", "Gamma"},
    });
    int createCount = 0;
    FlexBox* listBox = nullptr;
    s.root.add(dsl::forEach(
        todos,
        [](const TodoItem& item) { return item.id; },
        [&](const TodoItem& item) {
            ++createCount;
            return dsl::label(item.title).id("todo/" + item.id);
        },
        [](Label& lbl, const TodoItem& item) { lbl.accessibleName = item.title; }
    ).ref(listBox));

    s.frame(300.f, 200.f);
    check(createCount == 3);
    Widget* ptrA = listBox->children()[0].get();
    Widget* ptrB = listBox->children()[1].get();
    Widget* ptrC = listBox->children()[2].get();
    WeakRef<Widget> refB(*ptrB);

    // Externally destroy row B via destroyLater, then push a same-order update.
    s.c.destroyLater(*ptrB);
    s.c.flushDeferred();
    check(!refB.alive());
    todos.set({
        {"a", "Alpha2"},
        {"b", "Beta2"},
        {"c", "Gamma2"},
    });
    check(createCount == 4);
    check(listBox->children().size() == 3);
    check(listBox->children()[0].get() == ptrA);
    check(listBox->children()[0]->accessibleName == "Alpha2");
    check(listBox->children()[1]->accessibleName == "Beta2");
    check(listBox->children()[1]->parent() == listBox);
    check(listBox->children()[2].get() == ptrC);
    check(listBox->children()[2]->accessibleName == "Gamma2");

    // Externally detach row B via Widget::take() while keeping it alive, then push same-order.
    auto detached = listBox->take(*listBox->children()[1]);
    check(detached != nullptr);
    check(detached->parent() == nullptr);
    todos.set({
        {"a", "Alpha3"},
        {"b", "Beta3"},
        {"c", "Gamma3"},
    });
    check(createCount == 5);
    check(listBox->children().size() == 3);
    check(listBox->children()[0].get() == ptrA);
    check(listBox->children()[1].get() != detached.get());
    check(listBox->children()[1]->accessibleName == "Beta3");
    check(detached->accessibleName == "Beta2");
    check(listBox->children()[2].get() == ptrC);
}

void testDslTwoWayReverseBindingLifetime(gfx::FontFace face) {
    Scene s(face);
    ToggleSwitch* sw = nullptr;
    CheckBox* cb = nullptr;
    LineEdit* ed = nullptr;
    Slider* sl = nullptr;

    {
        Observable<bool> flag(true);
        Observable<std::string> text("hello");
        Observable<float> level(0.4f);

        s.root.add(dsl::col(
            dsl::toggle("Toggle").ref(sw).bind(flag),
            dsl::checkbox("Check").ref(cb).bind(flag),
            dsl::input().ref(ed).bind(text),
            dsl::slider(0.f, 1.f, 0.f).ref(sl).bind(level)
        ));
        s.frame(300.f, 200.f);
        check(sw->states.checked);
        check(cb->states.checked);
        check(ed->text() == "hello");
        check(near(sl->value(), 0.4f));
    }

    // Observables are now destroyed; widget mutations must be safe no-ops on reverse bindings.
    sw->setChecked(false);
    s.click(*cb);
    ed->setText("after_destroy");
    sl->setValue(0.9f);
    check(!sw->states.checked);
    check(!cb->states.checked);
    check(ed->text() == "after_destroy");
    check(near(sl->value(), 0.9f));
}

void testContainerQueryClearBreakpointsRestoresVisibility(gfx::FontFace face) {
    constexpr float inf = std::numeric_limits<float>::infinity();
    Scene s(face);
    auto& cq = s.root.emplace<ContainerQueryBox>();
    auto& compact = cq.addBreakpoint(0.f, std::make_unique<Label>("Compact"), 0.f, "compact");
    auto& medium = cq.addBreakpoint(500.f, std::make_unique<Label>("Medium"), 0.f, "medium");
    auto& wide = cq.addBreakpoint(900.f, std::make_unique<Label>("Wide"), 0.f, "wide");

    s.frame(320.f, 200.f);
    check(compact.visible);
    check(!medium.visible);
    check(!wide.visible);

    cq.setBreakpoints({});
    s.frame(320.f, 200.f);
    check(compact.visible);
    check(medium.visible);
    check(wide.visible);

    (void)cq.measure(inf, 200.f);
    check(compact.visible);
    check(medium.visible);
    check(wide.visible);
}

void testFlipAnimatorReducedMotionOnStepReset(gfx::FontFace face) {
    HeadlessEventLoop loop;
    Animator anim(loop);
    Scene s(face);
    auto& box = s.root.emplace<FlexBox>(Direction::Column, 10.f);
    auto& a = box.emplace<Widget>();
    auto& b = box.emplace<Widget>();
    a.preferred = {100.f, 40.f};
    b.preferred = {100.f, 40.f};
    s.frame(300.f, 200.f);

    // Multi-widget reduced-motion play: onStep resets unique_ptr<FlipAnimator> on first step.
    auto flip = std::make_unique<FlipAnimator>(anim, 24.f, 1.0f);
    flip->reducedMotion = true;
    flip->captureChildren(box);
    box.add(box.take(a));
    s.frame(300.f, 200.f);
    std::vector<std::string> events;
    flip->play(
        [&](Widget&, RectF) {
            events.push_back("step");
            flip.reset();
        },
        [&] { events.push_back("done"); });
    check(flip == nullptr);
    check(events.size() == 3);
    check(events[0] == "step");
    check(events[1] == "step");
    check(events[2] == "done");
    check(loop.activeTimerCount() == 0);

    // Cancelled prior batch callback fires before deferred reduced-motion onStep and new onDone.
    flip = std::make_unique<FlipAnimator>(anim, 24.f, 1.0f);
    flip->capture(a);
    a.preferred = {100.f, 70.f};
    s.frame(300.f, 200.f);
    events.clear();
    flip->play({}, [&] { events.push_back("prior_done"); });
    check(flip->isAnimating());
    loop.advance(Clock::Time(16));
    loop.run();
    check(events.empty());

    flip->reducedMotion = true;
    flip->capture(a);
    a.preferred = {100.f, 110.f};
    s.frame(300.f, 200.f);
    flip->play(
        [&](Widget&, RectF) {
            events.push_back("step");
            flip.reset();
        },
        [&] { events.push_back("new_done"); });
    check(flip == nullptr);
    check(events.size() == 3);
    check(events[0] == "prior_done");
    check(events[1] == "step");
    check(events[2] == "new_done");
    check(loop.activeTimerCount() == 0);
}

void testFlipAnimatorNaturalCompletionOnDoneReset(gfx::FontFace face) {
    HeadlessEventLoop loop;
    Animator anim(loop);
    Scene s(face);
    auto& box = s.root.emplace<FlexBox>(Direction::Column, 10.f);
    auto& a = box.emplace<Widget>();
    auto& b = box.emplace<Widget>();
    a.preferred = {100.f, 40.f};
    b.preferred = {100.f, 40.f};
    s.frame(300.f, 200.f);

    auto flip = std::make_unique<FlipAnimator>(anim, 28.f, 1.0f);
    flip->captureChildren(box);
    box.add(box.take(a));
    s.frame(300.f, 200.f);

    int stepCount = 0;
    int doneCount = 0;
    flip->play([&](Widget&, RectF) { ++stepCount; },
               [&] {
                   ++doneCount;
                   flip.reset();
               });
    check(flip->isAnimating());
    advanceUntilIdle(loop, anim, 400);
    check(stepCount > 0);
    check(doneCount == 1);
    check(flip == nullptr);
    check(!anim.hasActive());
    check(loop.activeTimerCount() == 0);
}

void testContainerQueryHeightBreakpointWithUnboundedHeight(gfx::FontFace face) {
    constexpr float inf = std::numeric_limits<float>::infinity();
    Scene s(face);
    auto& cq = s.root.emplace<ContainerQueryBox>();

    auto compactPtr = std::make_unique<Widget>();
    auto mediumPtr = std::make_unique<Widget>();
    auto tallMediumPtr = std::make_unique<Widget>();
    auto tallCompactPtr = std::make_unique<Widget>();
    compactPtr->preferred = {120.f, 30.f};
    mediumPtr->preferred = {400.f, 50.f};
    tallMediumPtr->preferred = {450.f, 250.f};
    tallCompactPtr->preferred = {150.f, 180.f};

    auto& compact = cq.addBreakpoint(0.f, std::move(compactPtr), 0.f, "compact");
    auto& medium = cq.addBreakpoint(500.f, std::move(mediumPtr), 0.f, "medium");
    auto& tallMedium = cq.addBreakpoint(500.f, std::move(tallMediumPtr), 300.f, "tall-medium");
    auto& tallCompact = cq.addBreakpoint(0.f, std::move(tallCompactPtr), 200.f, "tall-compact");

    // Unbounded height (e.g. vertical ScrollArea) matches width-only breakpoints, never minHeight > 0.
    const SizeF wideUnbounded = cq.measure(600.f, inf);
    check(cq.activeIndex() == 1);
    check(cq.activeBreakpointName() == "medium");
    check(!compact.visible);
    check(medium.visible);
    check(!tallMedium.visible);
    check(!tallCompact.visible);
    check(near(wideUnbounded.width, 400.f));
    check(near(wideUnbounded.height, 50.f));

    const SizeF narrowUnbounded = cq.measure(300.f, inf);
    check(cq.activeIndex() == 0);
    check(cq.activeBreakpointName() == "compact");
    check(compact.visible);
    check(!tallCompact.visible);
    check(near(narrowUnbounded.width, 120.f));
    check(near(narrowUnbounded.height, 30.f));

    // Definite finite height activates the height-gated breakpoint.
    s.frame(600.f, 400.f);
    check(cq.activeIndex() == 2);
    check(cq.activeBreakpointName() == "tall-medium");
    check(tallMedium.visible);
    check(!medium.visible);

    // Measuring again with +inf height drops back to width-only medium.
    (void)cq.measure(600.f, inf);
    check(cq.activeIndex() == 1);
    check(cq.activeBreakpointName() == "medium");
    check(medium.visible);
    check(!tallMedium.visible);
}

void testDslCheckBoxTwoWayAndConcepts(gfx::FontFace face) {
    static_assert(dsl::BindableReadOnly<CheckBox, bool>);
    static_assert(dsl::BindableTwoWay<CheckBox, bool>);
    static_assert(!dsl::BindableReadOnly<CheckBox, std::string>);
    static_assert(!dsl::BindableTwoWay<CheckBox, std::string>);
    static_assert(dsl::BindableReadOnly<Label, std::string>);
    static_assert(dsl::BindableReadOnly<Label, int>);
    static_assert(!dsl::BindableTwoWay<Label, std::string>);
    static_assert(!dsl::BindableReadOnly<FlexBox, bool>);

    Scene s(face);
    Observable<bool> flag(false);
    const Observable<bool>& constFlag = flag;
    auto inverted = makeComputed([&] { return !flag.get(); }, flag);

    CheckBox* cbDirect = nullptr;
    CheckBox* cbExplicit = nullptr;
    CheckBox* cbConst = nullptr;
    CheckBox* cbComputed = nullptr;
    std::vector<bool> observedChanges;

    s.root.add(dsl::col(
        dsl::checkbox("Direct")
            .ref(cbDirect)
            .bind(flag)
            .onChange([&](bool v) { observedChanges.push_back(v); }),
        dsl::checkbox("Explicit").ref(cbExplicit).bindTwoWay(flag),
        dsl::checkbox("Const").ref(cbConst).bind(constFlag),
        dsl::checkbox("Inverted").ref(cbComputed).bind(inverted)
    ).gap(6.f));

    s.frame(320.f, 240.f);
    check(!cbDirect->states.checked);
    check(!cbExplicit->states.checked);
    check(!cbConst->states.checked);
    check(cbComputed->states.checked);
    check(observedChanges.empty());

    // Click CheckBox -> updates Observable -> propagates to peers & Computed.
    s.click(*cbDirect);
    check(flag.get());
    check(cbDirect->states.checked);
    check(cbExplicit->states.checked);
    check(cbConst->states.checked);
    check(!cbComputed->states.checked);
    check(observedChanges.size() == 1);
    check(observedChanges.back() == true);

    // Programmatic CheckBox::setChecked on bindTwoWay peer propagates back to Observable.
    cbExplicit->setChecked(false);
    check(!flag.get());
    check(!cbDirect->states.checked);
    check(!cbConst->states.checked);
    check(cbComputed->states.checked);
    check(observedChanges.size() == 2);
    check(observedChanges.back() == false);

    // Read-only const binding does NOT reverse-write to Observable.
    cbConst->setChecked(true);
    check(!flag.get());

    // Observable::set updates every bound CheckBox.
    flag.set(true);
    check(cbDirect->states.checked);
    check(cbExplicit->states.checked);
    check(cbConst->states.checked);
    check(!cbComputed->states.checked);
}

void testDslDuplicateKeyReconciliationAndTypeSafety(gfx::FontFace face) {
    Scene s(face);
    auto& box = s.root.emplace<FlexBox>(Direction::Column, 4.f);
    dsl::KeyedReconciler<std::string> reconciler;

    int labelCreates = 0;
    int labelUpdates = 0;
    auto keyFn = [](const TodoItem& item) { return item.id; };
    auto createLabel = [&](const TodoItem& item) {
        ++labelCreates;
        return dsl::label(item.title).id("dup/" + item.id);
    };
    auto updateLabel = [&](Label& lbl, const TodoItem& item) {
        ++labelUpdates;
        lbl.accessibleName = item.title;
    };

    // Duplicate keys on initial reconcile: first occurrence wins, duplicates reported cleanly.
    const std::vector<TodoItem> initial{
        {"a", "Alpha1"}, {"b", "Beta1"}, {"a", "AlphaDup"}, {"b", "BetaDup"}};
    reconciler.reconcile(box, initial, keyFn, createLabel, updateLabel);
    check(reconciler.hadDuplicateKeys());
    check(reconciler.duplicateKeyCount() == 2);
    check(reconciler.size() == 2);
    check(labelCreates == 2);
    check(box.children().size() == 2);
    check(box.children()[0]->accessibleName == "Alpha1");
    check(box.children()[1]->accessibleName == "Beta1");

    Widget* ptrA = box.children()[0].get();
    Widget* ptrB = box.children()[1].get();
    const NodeId idA = ptrA->nodeId();
    const NodeId idB = ptrB->nodeId();

    // Repeated duplicate update in same unique order updates in place without corrupting children.
    const std::vector<TodoItem> dupUpdate{
        {"a", "Alpha2"}, {"a", "AlphaIgnored"}, {"b", "Beta2"}};
    reconciler.reconcile(box, dupUpdate, keyFn, createLabel, updateLabel);
    check(reconciler.hadDuplicateKeys());
    check(reconciler.duplicateKeyCount() == 1);
    check(labelCreates == 2);
    check(labelUpdates == 2);
    check(box.children().size() == 2);
    check(box.children()[0].get() == ptrA);
    check(box.children()[0]->nodeId() == idA);
    check(box.children()[0]->accessibleName == "Alpha2");
    check(box.children()[1].get() == ptrB);
    check(box.children()[1]->nodeId() == idB);
    check(box.children()[1]->accessibleName == "Beta2");

    // Clean unique update clears duplicate count and preserves surviving pointers.
    const std::vector<TodoItem> cleanUpdate{
        {"b", "Beta3"}, {"c", "Gamma"}, {"a", "Alpha3"}};
    reconciler.reconcile(box, cleanUpdate, keyFn, createLabel, updateLabel);
    check(!reconciler.hadDuplicateKeys());
    check(reconciler.duplicateKeyCount() == 0);
    check(reconciler.size() == 3);
    check(box.children().size() == 3);
    check(box.children()[0].get() == ptrB);
    check(box.children()[0]->accessibleName == "Beta3");
    check(box.children()[1]->accessibleName == "Gamma");
    check(box.children()[2].get() == ptrA);
    check(box.children()[2]->accessibleName == "Alpha3");

    // Reconciling a different CreatedW type for existing keys must safely replace without UB cast.
    int buttonCreates = 0;
    const std::vector<TodoItem> buttonItems{{"a", "BtnA"}, {"b", "BtnB"}};
    reconciler.reconcile(
        box, buttonItems, keyFn,
        [&](const TodoItem& item) {
            ++buttonCreates;
            return dsl::button(item.title).id("btn/" + item.id);
        },
        [](Button& btn, const TodoItem& item) { btn.accessibleName = item.title; });
    check(buttonCreates == 2);
    check(box.children().size() == 2);
    check(dynamic_cast<Button*>(box.children()[0].get()) != nullptr);
    check(dynamic_cast<Button*>(box.children()[1].get()) != nullptr);
    check(box.children()[0]->accessibleName == "BtnA");
    check(box.children()[1]->accessibleName == "BtnB");

    // Reactive dsl::forEach with duplicate keys keeps child list consistent.
    Observable<std::vector<TodoItem>> reactiveItems({{"x", "X1"}, {"x", "X2"}, {"y", "Y1"}});
    FlexBox* listBox = nullptr;
    s.root.add(dsl::forEach(
        reactiveItems,
        [](const TodoItem& item) { return item.id; },
        [](const TodoItem& item) { return dsl::label(item.title); },
        [](Label& lbl, const TodoItem& item) { lbl.accessibleName = item.title; }
    ).ref(listBox));
    check(listBox->children().size() == 2);
    Widget* ptrX = listBox->children()[0].get();
    check(ptrX->accessibleName == "X1");
    reactiveItems.set({{"y", "Y2"}, {"x", "X3"}});
    check(listBox->children().size() == 2);
    check(listBox->children()[1].get() == ptrX);
    check(listBox->children()[1]->accessibleName == "X3");
}

float sampleEaseAtMs(Easing easing, int ms) {
    HeadlessEventLoop loop;
    Animator anim(loop);
    float value = 0.0f;
    anim.tween(1, 0.0f, 1000.0f, 1000, easing, [&](float v) { value = v; });
    loop.advance(Clock::Time(ms));
    anim.tick();
    return value * 0.001f;
}

float sampleEaseDerivViaHandoff(Easing easing, int ms) {
    HeadlessEventLoop loop;
    Animator anim(loop);
    float atHandoff = 0.0f;
    anim.tween(1, 0.0f, 1000.0f, 1000, easing, [&](float v) { atHandoff = v; });
    loop.advance(Clock::Time(ms));
    anim.tick();
    float afterStep = atHandoff;
    constexpr float omega = 20.0f;
    anim.spring(1, 0.0f, atHandoff, [&](float v) { afterStep = v; }, {}, omega, 1.0f);
    constexpr int stepMs = 2;
    loop.advance(Clock::Time(stepMs));
    anim.tick();
    const double dt = double(stepMs) * 0.001;
    const double vel = double(afterStep - atHandoff) / (dt * std::exp(-double(omega) * dt));
    return float(vel * 0.001);
}

void checkEaseDerivativeMatch(Easing easing, int ms) {
    const float vMinus = sampleEaseAtMs(easing, ms - 1);
    const float vPlus = sampleEaseAtMs(easing, ms + 1);
    const float numericDeriv = (vPlus - vMinus) / 0.002f;
    const float handoffDeriv = sampleEaseDerivViaHandoff(easing, ms);
    const float tol = std::max(0.05f, std::abs(numericDeriv) * 0.04f);
    check(near(handoffDeriv, numericDeriv, tol));
}

void testAllNineEasingCurvesAndDerivatives(gfx::FontFace) {
    static_assert(static_cast<int>(Easing::Linear) == 0);
    static_assert(static_cast<int>(Easing::Smoothstep) == 1);
    static_assert(static_cast<int>(Easing::CubicOut) == 2);
    static_assert(static_cast<int>(Easing::CubicIn) == 3);
    static_assert(static_cast<int>(Easing::CubicInOut) == 4);
    static_assert(static_cast<int>(Easing::QuadOut) == 5);
    static_assert(static_cast<int>(Easing::BackOut) == 6);
    static_assert(static_cast<int>(Easing::ElasticOut) == 7);
    static_assert(static_cast<int>(Easing::BounceOut) == 8);

    check(near(sampleEaseAtMs(Easing::Linear, 500), 0.5f, 0.001f));
    check(near(sampleEaseAtMs(Easing::Smoothstep, 500), 0.5f, 0.001f));
    check(near(sampleEaseAtMs(Easing::CubicOut, 500), 0.875f, 0.001f));
    check(near(sampleEaseAtMs(Easing::CubicIn, 500), 0.125f, 0.001f));
    check(near(sampleEaseAtMs(Easing::CubicInOut, 250), 0.0625f, 0.001f));
    check(near(sampleEaseAtMs(Easing::CubicInOut, 500), 0.5f, 0.001f));
    check(near(sampleEaseAtMs(Easing::CubicInOut, 750), 0.9375f, 0.001f));
    check(near(sampleEaseAtMs(Easing::QuadOut, 500), 0.75f, 0.001f));
    check(sampleEaseAtMs(Easing::BackOut, 700) > 1.05f);
    check(sampleEaseAtMs(Easing::ElasticOut, 150) > 1.05f);
    check(near(sampleEaseAtMs(Easing::BounceOut, 545), 0.75f, 0.01f));
    check(near(sampleEaseAtMs(Easing::BounceOut, 818), 0.9375f, 0.01f));

    for (Easing easing : {Easing::Linear, Easing::Smoothstep, Easing::CubicOut, Easing::CubicIn,
                          Easing::CubicInOut, Easing::QuadOut, Easing::BackOut, Easing::ElasticOut,
                          Easing::BounceOut}) {
        check(near(sampleEaseAtMs(easing, 0), 0.0f, 0.002f));
        check(near(sampleEaseAtMs(easing, 1000), 1.0f, 0.002f));
        checkEaseDerivativeMatch(easing, 150);
        checkEaseDerivativeMatch(easing, 500);
        checkEaseDerivativeMatch(easing, 800);
    }
    checkEaseDerivativeMatch(Easing::BounceOut, 950);
}

void testSpring2DClosedFormAndRetargeting(gfx::FontFace) {
    Spring2D def;
    check(def.isSettled(0.0));
    check(near(def.target().x, 0.0f, 1e-4f));
    check(near(def.target().y, 0.0f, 1e-4f));

    Spring2D sp({10.f, -20.f}, {110.f, 180.f}, {30.f, -10.f}, 24.f, 0.6f);
    SpringSolver refX(10.f, 110.f, 30.f, 24.f, 0.6f);
    SpringSolver refY(-20.f, 180.f, -10.f, 24.f, 0.6f);
    check(near(sp.initialPosition().x, 10.f, 1e-4f));
    check(near(sp.initialPosition().y, -20.f, 1e-4f));
    check(near(sp.target().x, 110.f, 1e-4f));
    check(near(sp.target().y, 180.f, 1e-4f));
    check(near(sp.initialVelocity().x, 30.f, 1e-4f));
    check(near(sp.initialVelocity().y, -10.f, 1e-4f));
    check(near(float(sp.maxSettleSeconds()), float(refX.maxSettleSeconds()), 1e-4f));

    // Closed-form evaluation must match independent axes and be completely drift-free.
    const auto a = sp.evaluate(0.12);
    const auto b = sp.evaluate(0.12);
    check(a.position.x == b.position.x && a.position.y == b.position.y);
    check(a.velocity.x == b.velocity.x && a.velocity.y == b.velocity.y);
    check(near(a.position.x, refX.evaluate(0.12).position, 1e-4f));
    check(near(a.position.y, refY.evaluate(0.12).position, 1e-4f));
    check(!sp.isSettled(0.05));
    check(sp.isSettled(2.5));

    // Both axes must settle before Spring2D reports settled.
    Spring2D asym({100.f, 0.f}, {100.f, 200.f}, {}, 20.f, 1.0f);
    check(!asym.isSettled(0.05));
    check(asym.isSettled(2.0));

    // Velocity-preserving retargeting in 2D.
    const auto before = sp.evaluate(0.06);
    check(before.velocity.x > 100.f && before.velocity.y > 100.f);
    sp.retarget(0.06, {0.f, 0.f});
    const auto atZero = sp.evaluate(0.0);
    check(near(atZero.position.x, before.position.x, 0.01f));
    check(near(atZero.position.y, before.position.y, 0.01f));
    check(near(atZero.velocity.x, before.velocity.x, 0.05f));
    check(near(atZero.velocity.y, before.velocity.y, 0.05f));
    const auto afterTiny = sp.evaluate(0.005);
    check(afterTiny.position.x > before.position.x);
    check(afterTiny.position.y > before.position.y);

    sp.retarget(0.10, {50.f, -40.f}, 32.f, 1.0f);
    check(near(sp.omega(), 32.f, 1e-4f));
    check(near(sp.dampingRatio(), 1.0f, 1e-4f));
    check(sp.isSettled(1.5));
    const auto done = sp.evaluate(1.5);
    check(near(done.position.x, 50.f, 0.01f));
    check(near(done.position.y, -40.f, 0.01f));
}

void testSpring2DImpulse(gfx::FontFace) {
    // Impulse from rest produces a clean kick and settles back to origin.
    Spring2D wiggle({100.f, 200.f}, {100.f, 200.f}, {}, 24.f, 0.45f);
    check(wiggle.isSettled(0.0));
    wiggle.impulse(0.25, {450.f, -300.f});
    const auto atZero = wiggle.evaluate(0.0);
    check(!atZero.settled);
    check(near(atZero.position.x, 100.f, 0.01f));
    check(near(atZero.position.y, 200.f, 0.01f));
    check(near(atZero.velocity.x, 450.f, 0.05f));
    check(near(atZero.velocity.y, -300.f, 0.05f));
    const auto kicked = wiggle.evaluate(0.03);
    check(kicked.position.x > 105.f);
    check(kicked.position.y < 195.f);
    check(wiggle.isSettled(2.5));
    const auto settled = wiggle.evaluate(2.5);
    check(near(settled.position.x, 100.f, 0.01f));
    check(near(settled.position.y, 200.f, 0.01f));

    // Mid-flight impulse adds deltaVelocity while preserving position and target.
    Spring2D flight({0.f, 0.f}, {200.f, 50.f}, {}, 20.f, 0.8f);
    const auto mid = flight.evaluate(0.05);
    flight.impulse(0.05, {100.f, 200.f});
    const auto post = flight.evaluate(0.0);
    check(near(post.position.x, mid.position.x, 0.01f));
    check(near(post.position.y, mid.position.y, 0.01f));
    check(near(post.velocity.x, mid.velocity.x + 100.f, 0.05f));
    check(near(post.velocity.y, mid.velocity.y + 200.f, 0.05f));
    check(near(flight.target().x, 200.f, 1e-4f));
    check(near(flight.target().y, 50.f, 1e-4f));
    check(flight.isSettled(2.5));
}

} // namespace

int main() {
    try {
        auto face = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
        check(face.has_value());
        for (auto test : {testGrid2dRowsColsAndGaps, testGridMinMaxAndConstrainedFr,
                          testGridSpansAndAutoPlacement, testGridSpanningAutoDistribution,
                          testGridNamedAreasAndRtl, testGridUnboundedFrMeasure,
                          testContainerQueryBox, testContainerQueryIndefiniteMeasureAndClamp,
                          testContainerQueryClearBreakpointsRestoresVisibility,
                          testContainerQueryHeightBreakpointWithUnboundedHeight,
                          testSpringSolverThreeRegimes, testSpringRetargetAndAnimator,
                          testAllNineEasingCurvesAndDerivatives,
                          testSpring2DClosedFormAndRetargeting, testSpring2DImpulse,
                          testFlipAnimatorNormalAndReducedMotion, testFlipAnimatorCancelAndReplay,
                          testFlipAnimatorWidgetDestruction, testFlipAnimatorReentrantOnDoneReset,
                          testFlipAnimatorReducedMotionOnStepReset,
                          testFlipAnimatorNaturalCompletionOnDoneReset,
                          testDslBuildersAndFluentSetters, testDslReactiveBindings,
                          testDslForEachKeyedReconciliation, testDslForEachExternalDestroyAndTake,
                          testDslTwoWayReverseBindingLifetime, testDslCheckBoxTwoWayAndConcepts,
                          testDslDuplicateKeyReconciliationAndTypeSafety})
            test(*face);
    } catch (const std::exception& e) {
        std::cerr << "test_layout_spring_dsl failed at " << e.what() << '\n';
        return 1;
    }
    return 0;
}
