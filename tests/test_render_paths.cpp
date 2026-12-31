// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "../src/app/redraw_pacer.h"
#include "../src/gpu/metal_rects.h"
#include <nuski/gfx/painter.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace {
using namespace nuski;
using namespace nuski::gfx;
using namespace nuski::gpu::detail;
constexpr Rgba8 ink{43, 127, 219, 255};
constexpr Rgba8 translucent{156, 193, 41, 70};

void check(bool ok, const char* message) {
    if (ok) return;
    std::fprintf(stderr, "%s\n", message);
    std::exit(1);
}

void testFill() {
    DrawList fast, reference;
    Painter paint(fast);
    paint.setSemanticId(93);
    for (auto* list : {&fast, &reference})
        list->pushClip({5, 7, 94, 65}, CornerRadii::uniform(4));
    const float inf = std::numeric_limits<float>::infinity();
    for (auto c : {ink, translucent}) {
        for (RectF box : {RectF{0, 0, 24, 20}, {15.5f, 8, 2, 9}, {-10, 12, 1, 1},
                          {1, 2, inf, 3}, {inf, 12, 4, 2}, {1, 2, 0, 3}, {1e9f, 4, 1, 3}}) {
            paint.fillRoundedRect(box, {}, c);
            DrawPrim p{};
            p.x0 = box.x; p.y0 = box.y; p.x1 = box.right(); p.y1 = box.bottom();
            p.fill_rgba = c.premultiply().pack();
            p.semantic_id = 93;
            reference.append(p);
        }
    }
    check(fast.prims().size() == 4 && fast.prims().size() == reference.prims().size(), "fill culling");
    check(std::memcmp(fast.prims().data(), reference.prims().data(), fast.prims().size_bytes()) == 0,
          "plain fill changed a primitive, clip, semantic ID or premultiplication");
}

DrawPrim solid(float x = 1) {
    DrawPrim p{};
    p.x0 = x; p.y0 = 4; p.x1 = 43; p.y1 = 51; p.fill_rgba = ink.pack();
    return p;
}

void testClipAndFallback() {
    MetalDrawPlan plan;
    ClipGpu clip{{5, 7, 22, 33}, 0, {}};
    std::vector<ClipGpu> clips{{}, clip};
    auto p = solid(-12);
    p.clip_id = 1;
    auto build = [&] { plan.build({&p, 1}, clips, 100, 100, {}); };
    build();
    check(plan.solids.size() == 1 && !plan.needsSdf, "plain clip lost fast path");
    auto r = plan.solids.front();
    check(r.x0 == 5 && r.y0 == 7 && r.x1 == 22 && r.y1 == 33 && r.color == ink.pack(), "clip bounds");
    clips[1].rect.r_tr = 2;
    build();
    check(plan.needsSdf, "rounded clip fast path");
    clips[1] = clip;
    clips[1].parent = 2;
    build();
    check(plan.needsSdf, "ancestor clip fast path");
    clips[1] = clip;
    clips[1].rect.x0 = 5.25f;
    build();
    check(plan.needsSdf, "fractional clip fast path");
    p.clip_id = 0;
    p.x1 = 140;
    build();
    check(plan.solids.size() == 1 && plan.solids[0].x0 == 0 && plan.solids[0].x1 == 100, "viewport");
}

void testIneligible() {
    MetalDrawPlan plan;
    std::vector<DrawPrim> prims(9, solid());
    prims[0].fill_rgba = translucent.premultiply().pack();
    prims[1].flags = VerticalGradient;
    prims[2].flags = Rotated;
    prims[3].kind = unsigned(PrimKind::GlyphMask);
    prims[4].p3 = 2;
    prims[5].param_8_8 = 256;
    prims[6].x0 = 1.01f;
    prims[7].y0 = std::numeric_limits<float>::quiet_NaN();
    prims[8].clip_id = 7;
    for (const auto& p : prims) {
        plan.build({&p, 1}, {}, 100, 100, {});
        check(plan.needsSdf && plan.solids.empty(), "unsafe solid shader selection");
    }
}

void checkBatch(const MetalDraw& d, bool solidFill, std::size_t index, std::size_t count) {
    check(d.solid == solidFill && d.first == index && d.count == count, "mixed batch offsets");
}

void testOrdering() {
    MetalDrawPlan plan;
    auto complex = solid();
    complex.p0 = 6;
    auto full = solid(0);
    full.y0 = 0; full.x1 = 100; full.y1 = 100;
    std::vector<DrawPrim> list{complex, full};
    list.insert(list.end(), 32, solid());
    list.push_back(complex);
    list.insert(list.end(), 24, solid());
    plan.build(list, {}, 100, 100, {});
    check(plan.clear == ink && plan.solids.size() == 56 && plan.draws.size() == 3, "full cover");
    checkBatch(plan.draws[0], true, 0, 32);
    checkBatch(plan.draws[1], false, 34, 1);
    checkBatch(plan.draws[2], true, 32, 24);
    plan.build(list, {}, 100, 100, {}, false);
    check(plan.needsSdf && plan.draws.size() == 1 && plan.draws[0].count == list.size(), "reference");
    plan.build({}, {}, 20, 20, translucent);
    check(plan.draws.empty() && plan.solids.empty() && plan.clear == translucent, "frame reset");
}

void testBoundedSwitches() {
    MetalDrawPlan plan;
    std::vector<DrawPrim> list;
    for (int i = 0; i < 150; ++i) {
        list.insert(list.end(), 16, solid());
        list.push_back(solid(0.5f));
    }
    plan.build(list, {}, 100, 100, {});
    std::size_t count{};
    for (auto draw : plan.draws) count += draw.count;
    check(count == list.size() && plan.draws.size() <= 66, "unbounded switches or lost tail");
}

void testPacing() {
    using namespace std::chrono_literals;
    app::detail::RedrawPacer pacer;
    auto now = std::chrono::steady_clock::time_point{};
    for (int i = 0; i < 18; ++i) {
        now += 16ms;
        pacer.observe(now, 15'000'000);
    }
    auto delay = pacer.remainingMs(now);
    check(delay >= 12 && delay < 16, "acquire wait feedback");
    check(pacer.remainingMs(now + 3ms) == delay - 3, "callback work counted twice");
    check(pacer.remainingMs(now + 25ms) == 0, "late callback slept");
    now += 8ms;
    pacer.observe(now, 20'000);
    check(pacer.remainingMs(now) < 8, "did not follow faster display");
    now += 1s;
    pacer.observe(now, 16'000'000);
    check(pacer.remainingMs(now) == 0, "stale timing after idle");
    pacer.observe(now + 10ms, 0);
    check(pacer.remainingMs(now + 10ms) == 0, "paced an unavailable drawable");
}
} // namespace

int main() {
    testFill();
    testClipAndFallback();
    testIneligible();
    testOrdering();
    testBoundedSwitches();
    testPacing();
}
