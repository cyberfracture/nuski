// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/holo/mesh3d.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace nuski::holo {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr std::size_t kRings = 48u;
constexpr std::size_t kSides = 14u;
constexpr std::size_t kStride = kSides + 1u;

struct RotAngles {
    float sinY{};
    float cosY{1.0f};
    float sinP{};
    float cosP{1.0f};
};

RotAngles makeAngles(float yaw, float pitch) noexcept {
    return RotAngles{std::sin(yaw), std::cos(yaw), std::sin(pitch), std::cos(pitch)};
}

Vec3 rotateVec(Vec3 p, const RotAngles& a) noexcept {
    const float rx = p.x * a.cosY - p.z * a.sinY;
    const float rz = p.x * a.sinY + p.z * a.cosY;
    return Vec3{rx, p.y * a.cosP - rz * a.sinP, p.y * a.sinP + rz * a.cosP};
}

struct BakedVert {
    Vec3 pos{};
    Vec3 norm{};
};

struct BakedSurface {
    std::vector<BakedVert> verts;
    bool cullBackfaces{false};
    float frontSign{1.0f};
};

struct ProjVert {
    float sx{};
    float sy{};
    float sz{};
    float fresnel{};
    float lambert{};
};

Vec3 knotSpine(float u) noexcept {
    const float r = 0.91f + 0.43f * std::cos(3.0f * u);
    return Vec3{r * std::cos(2.0f * u), r * std::sin(2.0f * u), 0.50f * std::sin(3.0f * u)};
}

Vec3 trefoilPos(float u, float v) noexcept {
    const Vec3 tan = normalized(sub(knotSpine(u + 0.001f), knotSpine(u - 0.001f)));
    const Vec3 side = normalized(cross(tan, Vec3{0.0f, 0.0f, 1.0f}));
    const float a = kTwoPi * v;
    const Vec3 ring = scale(add(scale(side, std::cos(a)), scale(cross(tan, side), std::sin(a))), 0.29f);
    return add(knotSpine(u), ring);
}

Vec3 torusPos(float u, float v) noexcept {
    const float sv = std::sin(kTwoPi * v);
    const float cv = std::cos(kTwoPi * v);
    return Vec3{(1.0f + 0.47f * cv) * std::cos(u), (1.0f + 0.47f * cv) * std::sin(u), 0.47f * sv};
}

Vec3 mobiusPos(float u, float v) noexcept {
    const float w = (v * 2.0f - 1.0f) * 0.64f;
    const float r = 1.0f + w * std::cos(u * 0.5f);
    return Vec3{r * std::cos(u), r * std::sin(u), w * std::sin(u * 0.5f)};
}

Vec3 kleinPos(float u, float v) noexcept {
    const float sh = std::sin(u * 0.5f);
    const float ch = std::cos(u * 0.5f);
    const float sv = std::sin(kTwoPi * v);
    const float s2v = std::sin(2.0f * kTwoPi * v);
    const float r = 1.15f + ch * sv - sh * s2v * 0.5f;
    return Vec3{r * std::cos(u) * 0.72f, r * std::sin(u) * 0.72f, (sh * sv + ch * s2v * 0.5f) * 0.72f};
}

Vec3 hyperboloidPos(float u, float v) noexcept {
    const float z = (v * 2.0f - 1.0f) * 1.18f;
    const float r = std::sqrt(0.42f + z * z * 0.62f);
    const float twist = u + z * 0.55f;
    return Vec3{r * std::cos(twist) * 0.96f, z * 0.96f, r * std::sin(twist) * 0.96f};
}

Vec3 spherePos(float u, float v) noexcept {
    const float phi = (v - 0.5f) * kPi;
    const float cp = std::cos(phi);
    return Vec3{cp * std::cos(u) * 1.12f, std::sin(phi) * 1.12f, cp * std::sin(u) * 1.12f};
}

Vec3 surfacePos(ParametricMesh mesh, float u, float v) noexcept {
    switch (mesh) {
    case ParametricMesh::Trefoil:
        return trefoilPos(u, v);
    case ParametricMesh::Torus:
        return torusPos(u, v);
    case ParametricMesh::Mobius:
        return mobiusPos(u, v);
    case ParametricMesh::Klein:
        return kleinPos(u, v);
    case ParametricMesh::Hyperboloid:
        return hyperboloidPos(u, v);
    default:
        return spherePos(u, v);
    }
}

float detectWinding(const std::vector<BakedVert>& verts) noexcept {
    float vote = 0.0f;
    for (std::size_t i = 0; i < kRings; i += 4u) {
        for (std::size_t j = 0; j < kSides; j += 2u) {
            const BakedVert& a = verts[i * kStride + j];
            const BakedVert& b = verts[(i + 1u) * kStride + j];
            const BakedVert& c = verts[(i + 1u) * kStride + j + 1u];
            const float det = (b.pos.x - a.pos.x) * (a.pos.y - c.pos.y) -
                              (a.pos.y - b.pos.y) * (c.pos.x - a.pos.x);
            if (a.norm.z > 0.25f) {
                vote += det;
            }
        }
    }
    return (vote >= 0.0f) ? 1.0f : -1.0f;
}

BakedSurface bakeSurface(ParametricMesh mesh) {
    BakedSurface out{};
    out.verts.reserve((kRings + 1u) * kStride);
    for (std::size_t i = 0; i <= kRings; ++i) {
        const float u = kTwoPi * static_cast<float>(i) / static_cast<float>(kRings);
        for (std::size_t j = 0; j <= kSides; ++j) {
            const float v = static_cast<float>(j) / static_cast<float>(kSides);
            const Vec3 p = surfacePos(mesh, u, v);
            const Vec3 du = sub(surfacePos(mesh, u + 0.004f, v), surfacePos(mesh, u - 0.004f, v));
            const Vec3 dv = sub(surfacePos(mesh, u, v + 0.004f), surfacePos(mesh, u, v - 0.004f));
            out.verts.push_back(BakedVert{p, normalized(cross(du, dv))});
        }
    }
    out.cullBackfaces = (mesh == ParametricMesh::Trefoil || mesh == ParametricMesh::Torus ||
                         mesh == ParametricMesh::HarmonicSphere);
    out.frontSign = detectWinding(out.verts);
    return out;
}

const BakedSurface& cachedSurface(ParametricMesh mesh) {
    static const BakedSurface kTrefoil = bakeSurface(ParametricMesh::Trefoil);
    static const BakedSurface kTorus = bakeSurface(ParametricMesh::Torus);
    static const BakedSurface kMobius = bakeSurface(ParametricMesh::Mobius);
    static const BakedSurface kKlein = bakeSurface(ParametricMesh::Klein);
    static const BakedSurface kHyper = bakeSurface(ParametricMesh::Hyperboloid);
    static const BakedSurface kSphere = bakeSurface(ParametricMesh::HarmonicSphere);
    switch (mesh) {
    case ParametricMesh::Trefoil:
        return kTrefoil;
    case ParametricMesh::Torus:
        return kTorus;
    case ParametricMesh::Mobius:
        return kMobius;
    case ParametricMesh::Klein:
        return kKlein;
    case ParametricMesh::Hyperboloid:
        return kHyper;
    default:
        return kSphere;
    }
}

float harmonicDisp(Vec3 p, float phase) noexcept {
    const float h1 = std::sin(p.x * 3.0f + phase) * std::cos(p.y * 3.0f - phase * 0.7f);
    const float h2 = std::sin(p.z * 5.0f + phase * 1.4f) * std::cos(p.x * 4.0f + p.y * 4.0f);
    return 1.0f + 0.14f * h1 + 0.08f * h2;
}

unsigned clampToDim(float v, unsigned limit) noexcept {
    if (!std::isfinite(v) || v <= 0.0f) {
        return 0u;
    }
    const auto limF = static_cast<float>(limit);
    return (v >= limF) ? limit : static_cast<unsigned>(v);
}

void clipGlassEdge(float val, float slope, float& lo, float& hi) noexcept {
    if (slope > 1e-7f) {
        lo = std::max(lo, -val / slope);
    } else if (slope < -1e-7f) {
        hi = std::min(hi, -val / slope);
    } else if (val < 0.0f) {
        lo = hi + 1.0f;
    }
}

struct GlassTriSetup {
    ProjVert a{};
    ProjVert b{};
    ProjVert c{};
    float ds0{};
    float ds1{};
    float dt0{};
    float dt1{};
    float dzDx{};
    float dfDx{};
    float dlDx{};
    unsigned x0{};
    unsigned x1{};
    unsigned y0{};
    unsigned y1{};
    bool valid{false};
};

GlassTriSetup makeGlassSetup(const HoloFb& fb, ProjVert a, ProjVert b, ProjVert c,
                             bool cull, float frontSign) noexcept {
    GlassTriSetup out{};
    const float det = (b.sx - a.sx) * (c.sy - a.sy) - (b.sy - a.sy) * (c.sx - a.sx);
    if (std::fabs(det) < 1e-3f || (cull && det * frontSign < 0.0f)) {
        return out;
    }
    const float inv = 1.0f / det;
    const float minX = std::min({a.sx, b.sx, c.sx});
    const float maxX = std::max({a.sx, b.sx, c.sx});
    const float minY = std::min({a.sy, b.sy, c.sy});
    const float maxY = std::max({a.sy, b.sy, c.sy});
    if (maxX < 0.0f || minX >= static_cast<float>(fb.width()) ||
        maxY < 0.0f || minY >= static_cast<float>(fb.height())) {
        return out;
    }
    out.a = a;
    out.b = b;
    out.c = c;
    out.ds0 = (c.sy - a.sy) * inv;
    out.ds1 = -(c.sx - a.sx) * inv;
    out.dt0 = -(b.sy - a.sy) * inv;
    out.dt1 = (b.sx - a.sx) * inv;
    out.dzDx = out.ds0 * (b.sz - a.sz) + out.dt0 * (c.sz - a.sz);
    out.dfDx = out.ds0 * (b.fresnel - a.fresnel) + out.dt0 * (c.fresnel - a.fresnel);
    out.dlDx = out.ds0 * (b.lambert - a.lambert) + out.dt0 * (c.lambert - a.lambert);
    out.x0 = clampToDim(std::floor(minX), fb.width());
    out.x1 = clampToDim(std::ceil(maxX), fb.width());
    out.y0 = clampToDim(std::floor(minY), fb.height());
    out.y1 = clampToDim(std::ceil(maxY), fb.height());
    out.valid = (out.x0 < out.x1 && out.y0 < out.y1);
    return out;
}

void shadeGlassPx(HoloFb& fb, unsigned x, unsigned y, float z, float fr, float lm,
                  Rgb8 hull, Rgb8 rim, float alphaScale) noexcept {
    const float depth = std::clamp(0.68f + z * 0.24f, 0.35f, 1.15f);
    const float hA = (0.10f + 0.18f * lm) * depth;
    const float rA = (0.74f * fr) * depth;
    const float total = std::clamp((hA + rA) * alphaScale, 0.0f, 0.78f);
    if (total <= bayer4(x >> 1u, y >> 1u) * 0.56f) {
        return;
    }
    const float mixT = std::clamp(rA / std::max(hA + rA, 1e-4f), 0.0f, 1.0f);
    const Rgb8 col = lerpRgb(hull, rim, mixT);
    const auto a256 = static_cast<std::uint32_t>(std::clamp(total * 1.12f, 0.0f, 0.85f) * 256.0f);
    fb.blendOverU8(x, y, col, a256);
}

void rasterGlassRow(HoloFb& fb, const GlassTriSetup& g, unsigned y,
                    Rgb8 hull, Rgb8 rim, float alphaScale) noexcept {
    const float dy = static_cast<float>(y) + 0.5f - g.a.sy;
    const float dx0 = static_cast<float>(g.x0) + 0.5f - g.a.sx;
    const float s0 = dx0 * g.ds0 + dy * g.ds1;
    const float t0 = dx0 * g.dt0 + dy * g.dt1;
    const unsigned spanW = g.x1 - g.x0 - 1u;
    float lo = 0.0f;
    float hi = static_cast<float>(spanW);
    clipGlassEdge(s0 + 0.002f, g.ds0, lo, hi);
    clipGlassEdge(t0 + 0.002f, g.dt0, lo, hi);
    clipGlassEdge(1.002f - s0 - t0, -(g.ds0 + g.dt0), lo, hi);
    if (lo > hi || hi < 0.0f) {
        return;
    }
    const unsigned k0 = clampToDim(std::ceil(lo), spanW);
    const unsigned k1 = clampToDim(std::floor(hi), spanW);
    if (k0 > k1) {
        return;
    }
    const float s = s0 + static_cast<float>(k0) * g.ds0;
    const float t = t0 + static_cast<float>(k0) * g.dt0;
    float z = g.a.sz + s * (g.b.sz - g.a.sz) + t * (g.c.sz - g.a.sz);
    float fr = g.a.fresnel + s * (g.b.fresnel - g.a.fresnel) + t * (g.c.fresnel - g.a.fresnel);
    float lm = g.a.lambert + s * (g.b.lambert - g.a.lambert) + t * (g.c.lambert - g.a.lambert);
    for (unsigned k = k0; k <= k1; ++k) {
        const unsigned x = g.x0 + k;
        if (fb.zUpdate(x, y, z)) {
            shadeGlassPx(fb, x, y, z, fr, lm, hull, rim, alphaScale);
        }
        z += g.dzDx;
        fr += g.dfDx;
        lm += g.dlDx;
    }
}

void rasterGlassTri(HoloFb& fb, ProjVert a, ProjVert b, ProjVert c, bool cull, float frontSign,
                    Rgb8 hull, Rgb8 rim, float alphaScale) noexcept {
    const GlassTriSetup setup = makeGlassSetup(fb, a, b, c, cull, frontSign);
    if (!setup.valid) {
        return;
    }
    for (unsigned y = setup.y0; y < setup.y1; ++y) {
        rasterGlassRow(fb, setup, y, hull, rim, alphaScale);
    }
}

std::vector<ProjVert> projectBakedVerts(const BakedSurface& data, ParametricMesh mesh,
                                        const OrbitCamera& cam, float timeSec,
                                        float w, float h) {
    const RotAngles ang = makeAngles(cam.yaw, cam.pitch);
    const float dist = std::max(1.2f, cam.distance);
    const float camScale = std::min(w / 3.3f, h / 3.1f) * std::clamp(cam.fovScale, 0.2f, 8.0f) *
                           (3.1f / dist);
    const float cx = w * 0.5f + cam.panX;
    const float cy = h * 0.5f + cam.panY;
    const float phase = timeSec * 1.6f;
    const bool harmonic = (mesh == ParametricMesh::HarmonicSphere);
    std::vector<ProjVert> out;
    out.reserve(data.verts.size());
    for (const BakedVert& v : data.verts) {
        const Vec3 p = harmonic ? scale(v.pos, harmonicDisp(v.pos, phase)) : v.pos;
        const Vec3 rp = rotateVec(p, ang);
        const Vec3 rn = rotateVec(v.norm, ang);
        const float zoom = camScale * 4.5f / std::max(1.2f, 4.5f - rp.z * 0.55f);
        const float fr = std::clamp(1.0f - std::fabs(rn.z), 0.0f, 1.0f);
        const float lm = std::clamp(std::fabs(-0.45f * rn.x + 0.65f * rn.y + 0.60f * rn.z), 0.0f, 1.0f);
        out.push_back(ProjVert{cx + rp.x * zoom, cy - rp.y * zoom, rp.z, fr * fr * fr, lm});
    }
    return out;
}

void drawSurfaceLattice(HoloFb& fb, const std::vector<ProjVert>& verts, std::size_t ringStep,
                        Rgb8 rim, Rgb8 hull) {
    for (std::size_t i = 0; i < kRings; i += ringStep) {
        for (std::size_t j = 0; j < kSides; ++j) {
            const ProjVert& a = verts[i * kStride + j];
            const ProjVert& b = verts[i * kStride + j + 1u];
            fb.lineAAZ(a.sx, a.sy, a.sz, b.sx, b.sy, b.sz, rim, 0.60f, 0.88f, 0.06f, 0.14f);
        }
    }
    for (std::size_t j = 0; j < kSides; j += 2u) {
        for (std::size_t i = 0; i < kRings; ++i) {
            const ProjVert& a = verts[i * kStride + j];
            const ProjVert& b = verts[(i + 1u) * kStride + j];
            fb.lineAAZ(a.sx, a.sy, a.sz, b.sx, b.sy, b.sz, hull, 0.50f, 0.66f, 0.06f, 0.09f);
        }
    }
}

void drawSurfaceNodes(HoloFb& fb, const std::vector<ProjVert>& verts, std::size_t step, Rgb8 core) {
    const int wi = static_cast<int>(fb.width());
    const int hi = static_cast<int>(fb.height());
    for (std::size_t i = 0; i < kRings; i += step) {
        for (std::size_t j = 0; j < kSides; j += 2u) {
            const ProjVert& v = verts[i * kStride + j];
            const int xi = static_cast<int>(std::lround(v.sx));
            const int yi = static_cast<int>(std::lround(v.sy));
            if (xi >= 0 && yi >= 0 && xi < wi && yi < hi &&
                v.sz + 0.08f >= fb.zAt(static_cast<unsigned>(xi), static_cast<unsigned>(yi))) {
                fb.pixelBlip(v.sx, v.sy, core, core, 1);
            }
        }
    }
}

void renderBakedSurface(HoloFb& fb, ParametricMesh mesh, const OrbitCamera& cam, float timeSec,
                        const HoloPalette& pal) {
    const BakedSurface& data = cachedSurface(mesh);
    const std::vector<ProjVert> verts = projectBakedVerts(
        data, mesh, cam, timeSec, static_cast<float>(fb.width()), static_cast<float>(fb.height()));
    fb.clearZBuf(false);
    for (std::size_t i = 0; i < kRings; ++i) {
        for (std::size_t j = 0; j < kSides; ++j) {
            const std::size_t a = i * kStride + j;
            const std::size_t b = a + kStride;
            rasterGlassTri(fb, verts[a], verts[b], verts[b + 1u], data.cullBackfaces,
                           data.frontSign, pal.secondary, pal.primary, 1.0f);
            rasterGlassTri(fb, verts[a], verts[b + 1u], verts[a + 1u], data.cullBackfaces,
                           data.frontSign, pal.secondary, pal.primary, 1.0f);
        }
    }
    const std::size_t ringStep = (fb.height() < 220u) ? 4u : 2u;
    drawSurfaceLattice(fb, verts, ringStep, pal.primary, pal.secondary);
    drawSurfaceNodes(fb, verts, ringStep * 2u, pal.text);
}

struct LorenzPt {
    Vec3 pos{};
    float vel{};
};

Vec3 lorenzDeriv(Vec3 p) noexcept {
    return Vec3{10.0f * (p.y - p.x), p.x * (28.0f - p.z) - p.y, p.x * p.y - 2.666667f * p.z};
}

Vec3 lorenzRk4(Vec3 p, float dt) noexcept {
    const Vec3 k1 = lorenzDeriv(p);
    const Vec3 k2 = lorenzDeriv(add(p, scale(k1, 0.5f * dt)));
    const Vec3 k3 = lorenzDeriv(add(p, scale(k2, 0.5f * dt)));
    const Vec3 k4 = lorenzDeriv(add(p, scale(k3, dt)));
    const Vec3 sum = add(add(k1, scale(add(k2, k3), 2.0f)), k4);
    return scale(sum, dt / 6.0f);
}

const std::vector<LorenzPt>& lorenzCurve() {
    static const std::vector<LorenzPt> kCurve = [] {
        std::vector<LorenzPt> pts;
        pts.reserve(3200u);
        Vec3 p{1.0f, 1.0f, 1.0f};
        constexpr float kDt = 0.0065f;
        for (int step = 0; step < 3600; ++step) {
            const Vec3 dp = lorenzRk4(p, kDt);
            p = add(p, dp);
            if (step >= 400) {
                const float speed = length(dp) / kDt;
                const float vel = std::clamp((speed - 18.0f) / 105.0f, 0.0f, 1.0f);
                pts.push_back(LorenzPt{Vec3{p.x * 0.062f, (p.z - 25.0f) * 0.062f, p.y * 0.062f}, vel});
            }
        }
        return pts;
    }();
    return kCurve;
}

std::size_t cometBehind(std::size_t idx, std::size_t len, const std::array<std::size_t, 3>& heads) noexcept {
    std::size_t best = len;
    for (std::size_t h : heads) {
        best = std::min(best, (h + len - idx) % len);
    }
    return best;
}

void drawLorenzEyes(HoloFb& fb, const OrthoCam25& cam, const HoloPalette& pal) {
    const ProjectedPt o = cam.project(Vec3{0.0f, 0.0f, 0.0f});
    for (Vec3 tip : {Vec3{1.3f, 0.0f, 0.0f}, Vec3{0.0f, 1.3f, 0.0f}, Vec3{0.0f, 0.0f, 1.3f}}) {
        const ProjectedPt t = cam.project(tip);
        fb.lineAA(o.sx, o.sy, t.sx, t.sy, pal.dim, 0.5f, 0.0f, 0.28f, false);
    }
    const float eq = 8.485281f * 0.062f;
    const float ez = 2.0f * 0.062f;
    const bool add = !pal.light;
    for (float sign : {-1.0f, 1.0f}) {
        const ProjectedPt p = cam.project(Vec3{sign * eq, ez, sign * eq});
        fb.ringAA(p.sx, p.sy, 6.5f, pal.primary, 0.65f, 1.5f, 0.55f, add);
        fb.dotGlow(p.sx, p.sy, pal.warn, 1.5f, 4.2f, 0.72f, add);
    }
}

std::size_t lorenzHeadIndex(float timeSec, std::size_t len) noexcept {
    if (!std::isfinite(timeSec) || timeSec <= 0.0f || len == 0u) {
        return 0u;
    }
    const float wrapped = std::fmod(timeSec * 140.0f, static_cast<float>(len));
    return static_cast<std::size_t>(std::max(0.0f, wrapped)) % len;
}

void drawLorenzSegment(HoloFb& fb, ProjectedPt prev, ProjectedPt cur, float vel,
                       std::size_t behind, const HoloPalette& pal) {
    const Rgb8 velCol = (vel < 0.5f) ? lerpRgb(pal.secondary, pal.primary, vel * 2.0f)
                                     : lerpRgb(pal.primary, pal.alert, (vel - 0.5f) * 2.0f);
    const bool isComet = behind < 72u;
    const float cometF = isComet ? (1.0f - static_cast<float>(behind) / 72.0f) : 0.0f;
    const Rgb8 col = isComet ? lerpRgb(velCol, pal.warn, cometF) : velCol;
    const float alpha = isComet ? (0.58f + 0.38f * cometF)
                                : std::clamp(0.36f + cur.depth * 0.22f, 0.18f, 0.74f);
    fb.lineAA(prev.sx, prev.sy, cur.sx, cur.sy, col, isComet ? 0.90f : 0.62f,
              isComet ? 2.4f : 1.1f, alpha, !pal.light);
}

void renderLorenz(HoloFb& fb, const OrbitCamera& cam, float timeSec, const HoloPalette& pal) {
    const OrthoCam25 cam25 =
        OrthoCam25::fromOrbit(cam, static_cast<float>(fb.width()), static_cast<float>(fb.height()));
    drawLorenzEyes(fb, cam25, pal);
    const std::vector<LorenzPt>& curve = lorenzCurve();
    const std::size_t len = curve.size();
    const std::size_t h0 = lorenzHeadIndex(timeSec, len);
    const std::array<std::size_t, 3> heads{h0, (h0 + len / 3u) % len, (h0 + (len * 2u) / 3u) % len};
    ProjectedPt prev = cam25.project(curve[0].pos);
    for (std::size_t idx = 1u; idx < len; ++idx) {
        const ProjectedPt cur = cam25.project(curve[idx].pos);
        if (std::fabs(cur.sx - prev.sx) + std::fabs(cur.sy - prev.sy) < 1.35f) {
            continue;
        }
        drawLorenzSegment(fb, prev, cur, curve[idx].vel, cometBehind(idx, len, heads), pal);
        prev = cur;
    }
    const bool add = !pal.light;
    for (std::size_t h : heads) {
        const ProjectedPt cp = cam25.project(curve[h].pos);
        fb.dotGlow(cp.sx, cp.sy, pal.warn, 2.2f, 6.8f, 0.94f, add);
        fb.dotGlow(cp.sx, cp.sy, pal.text, 1.2f, 2.8f, 1.0f, add);
    }
}

Vec3 helixPt(float frac, float strand, float spin) noexcept {
    const float ang = frac * kTwoPi * 2.2f + strand * kPi + spin;
    return Vec3{0.72f * std::cos(ang), (frac - 0.5f) * 2.25f, 0.72f * std::sin(ang)};
}

void drawHelixStrands(HoloFb& fb, const OrthoCam25& cam, float spin, const HoloPalette& pal) {
    const bool add = !pal.light;
    const std::array<std::pair<float, Rgb8>, 2> strands{{{0.0f, pal.primary}, {1.0f, pal.secondary}}};
    for (const auto& [strand, col] : strands) {
        ProjectedPt prev = cam.project(helixPt(0.0f, strand, spin));
        for (int k = 1; k <= 72; ++k) {
            const float f = static_cast<float>(k) / 72.0f;
            const ProjectedPt cur = cam.project(helixPt(f, strand, spin));
            const float alpha = std::clamp(0.48f + cur.depth * 0.30f, 0.25f, 0.95f);
            fb.lineAA(prev.sx, prev.sy, cur.sx, cur.sy, col, 1.05f, 2.6f, alpha, add);
            prev = cur;
        }
    }
}

void renderDoubleHelix(HoloFb& fb, const OrbitCamera& cam, float timeSec, const HoloPalette& pal) {
    const OrthoCam25 cam25 =
        OrthoCam25::fromOrbit(cam, static_cast<float>(fb.width()), static_cast<float>(fb.height()));
    const float spin = timeSec * 0.75f;
    const bool additive = !pal.light;
    drawHelixStrands(fb, cam25, spin, pal);
    for (int i = 0; i < 18; ++i) {
        const float f = (static_cast<float>(i) + 0.5f) / 18.0f;
        const Vec3 a = helixPt(f, 0.0f, spin);
        const Vec3 b = helixPt(f, 1.0f, spin);
        const Vec3 mid = scale(add(a, b), 0.5f);
        const ProjectedPt pa = cam25.project(a);
        const ProjectedPt pm = cam25.project(mid);
        const ProjectedPt pb = cam25.project(b);
        const bool alt = (i & 1) == 0;
        const Rgb8 c1 = alt ? pal.warn : pal.primary;
        const Rgb8 c2 = alt ? pal.alert : pal.secondary;
        const float alpha = std::clamp(0.50f + pm.depth * 0.28f, 0.28f, 0.94f);
        fb.lineAA(pa.sx, pa.sy, pm.sx, pm.sy, c1, 0.72f, 1.8f, alpha, additive);
        fb.lineAA(pm.sx, pm.sy, pb.sx, pb.sy, c2, 0.72f, 1.8f, alpha, additive);
        fb.dotGlow(pa.sx, pa.sy, pal.primary, 1.5f, 4.0f, alpha, additive);
        fb.dotGlow(pb.sx, pb.sy, pal.secondary, 1.5f, 4.0f, alpha, additive);
        fb.pixelBlip(pm.sx, pm.sy, pal.text, pal.text, 1);
    }
}

void drawGimbal3D(HoloFb& fb, const OrbitCamera& cam, const HoloPalette& pal) {
    if (fb.width() < 200u || fb.height() < 140u) {
        return;
    }
    const float cx = 38.0f;
    const float cy = static_cast<float>(fb.height()) - 38.0f;
    const float len = 22.0f;
    const RotAngles ang = makeAngles(cam.yaw, cam.pitch);
    const bool add = !pal.light;
    fb.ringAA(cx, cy, len + 4.0f, pal.dim, 0.5f, 0.0f, 0.38f, false);
    const std::array<std::pair<Vec3, Rgb8>, 3> axes{{
        {Vec3{1.0f, 0.0f, 0.0f}, pal.secondary},
        {Vec3{0.0f, 1.0f, 0.0f}, pal.primary},
        {Vec3{0.0f, 0.0f, 1.0f}, pal.warn},
    }};
    for (const auto& [axis, col] : axes) {
        const Vec3 r = rotateVec(axis, ang);
        const float tx = cx + r.x * len;
        const float ty = cy - r.y * len;
        fb.lineAA(cx, cy, tx, ty, col, 0.85f, 1.2f, 0.90f, add);
        fb.dotGlow(tx, ty, col, 1.3f, 2.0f, 0.92f, add);
    }
}

float hash2(int ix, int iy) noexcept {
    std::uint32_t h = static_cast<std::uint32_t>(ix) * 374761393u +
                      static_cast<std::uint32_t>(iy) * 668265263u;
    h = (h ^ (h >> 13u)) * 1274126177u;
    return static_cast<float>((h ^ (h >> 16u)) & 0xFFFFu) * (2.0f / 65535.0f) - 1.0f;
}

float valNoise2(float x, float y) noexcept {
    const int ix = static_cast<int>(std::floor(x));
    const int iy = static_cast<int>(std::floor(y));
    const float fx = x - static_cast<float>(ix);
    const float fy = y - static_cast<float>(iy);
    const float ux = fx * fx * (3.0f - 2.0f * fx);
    const float uy = fy * fy * (3.0f - 2.0f * fy);
    const float a = hash2(ix, iy);
    const float b = hash2(ix + 1, iy);
    const float c = hash2(ix, iy + 1);
    const float d = hash2(ix + 1, iy + 1);
    return (a + (b - a) * ux) + ((c + (d - c) * ux) - (a + (b - a) * ux)) * uy;
}

float fbm2(float x, float y) noexcept {
    return 0.55f * valNoise2(x, y) +
           0.30f * valNoise2(x * 2.07f + 3.1f, y * 2.03f - 1.7f) +
           0.15f * valNoise2(x * 4.19f - 5.3f, y * 4.11f + 2.9f);
}

struct CraterSample {
    float gx{};
    float gy{};
    float albedo{0.85f};
};

CraterSample evalLunarSurface(float nx, float ny, float nz) noexcept {
    constexpr std::array<std::array<float, 3>, 8> kCraters{{
        {-0.14f, 0.56f, 0.085f}, {-0.28f, -0.12f, 0.078f}, {-0.46f, -0.06f, 0.056f},
        {-0.10f, -0.60f, 0.064f}, {0.26f, 0.34f, 0.070f}, {0.46f, 0.24f, 0.060f},
        {-0.34f, 0.38f, 0.058f}, {0.32f, -0.40f, 0.055f},
    }};
    float gx = 0.0f;
    float gy = 0.0f;
    float ejecta = 0.0f;
    for (std::size_t i = 0; i < kCraters.size(); ++i) {
        const float dx = (nx - kCraters[i][0]) / kCraters[i][2];
        const float dy = (ny - kCraters[i][1]) / kCraters[i][2];
        const float r2 = dx * dx + dy * dy;
        if (r2 < 1.82f && r2 > 1e-4f) {
            const float r = std::sqrt(r2);
            const float dh = (r < 0.72f)
                                 ? (0.55f * r)
                                 : ((r < 0.96f) ? (2.2f * std::max(0.0f, 1.0f - std::fabs(r - 0.84f) / 0.12f))
                                                : (-0.70f * std::max(0.0f, (1.35f - r) / 0.39f)));
            gx += dh * (dx / r);
            gy += dh * (dy / r);
            ejecta += (r > 0.75f && r < 1.25f) ? 0.06f : -0.04f;
        }
    }
    const float maria = 0.84f + 0.14f * fbm2(nx * 3.8f + nz * 0.8f, ny * 3.8f) +
                        0.06f * valNoise2(nx * 14.0f, ny * 14.0f);
    return CraterSample{gx, gy, std::clamp(maria + ejecta, 0.32f, 1.12f)};
}

struct PlanetGeom {
    float cx{};
    float cy{};
    float rEq{};
    float rPol{};
};

PlanetGeom makePlanetGeom(const HoloFb& fb, const OrbitCamera& cam, const PlanetDesc& desc) noexcept {
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    const float dist = std::max(1.2f, cam.distance);
    const float rEq = std::max(6.0f, std::min(wf, hf) * std::clamp(desc.radiusScale, 0.05f, 0.49f) *
                                         std::clamp(cam.fovScale, 0.25f, 4.0f) * (3.1f / dist));
    const float rPol = desc.banded ? (rEq * 0.90f) : rEq;
    return PlanetGeom{wf * 0.5f + cam.panX, hf * 0.5f + cam.panY, rEq, rPol};
}

Rgb8 planetSurfaceAlbedo(const PlanetDesc& desc, float sx, float sy, float sz,
                         float& outGx, float& outGy) noexcept {
    if (desc.craters) {
        const CraterSample cs = evalLunarSurface(sx, sy, sz);
        outGx = cs.gx * 0.22f;
        outGy = cs.gy * 0.22f;
        return scaleRgb(lerpRgb(desc.baseColor, desc.bandColor, 0.35f), cs.albedo);
    }
    if (desc.banded) {
        const float turb = 0.08f * fbm2(sx * 3.5f + sz * 2.2f, sy * 6.0f);
        const float lat = sy + turb;
        const float band = 0.5f + 0.32f * std::sin(lat * 15.0f) + 0.18f * std::sin(lat * 31.0f);
        const float pole = std::clamp(1.0f - 0.28f * sy * sy, 0.65f, 1.0f);
        return scaleRgb(lerpRgb(desc.baseColor, desc.bandColor, std::clamp(band, 0.0f, 1.0f)), pole);
    }
    const float clouds = 0.5f + 0.5f * fbm2(sx * 2.8f + sz * 1.4f, sy * 2.8f);
    return lerpRgb(desc.baseColor, desc.bandColor, clouds * 0.45f);
}

struct PlanetShadeCtx {
    const PlanetDesc& desc;
    const HoloPalette& pal;
    Vec3 sun{};
    float sinTilt{};
    float cosTilt{1.0f};
    float sinYaw{};
    float cosYaw{1.0f};
};

Rgb8 shadePlanetPoint(const PlanetShadeCtx& ctx, float nx, float ny, float nz) noexcept {
    const float tx = nx * ctx.cosTilt - ny * ctx.sinTilt;
    const float ty = nx * ctx.sinTilt + ny * ctx.cosTilt;
    const float sx = tx * ctx.cosYaw - nz * ctx.sinYaw;
    const float sz = tx * ctx.sinYaw + nz * ctx.cosYaw;
    float gx = 0.0f;
    float gy = 0.0f;
    const Rgb8 albedo = planetSurfaceAlbedo(ctx.desc, sx, ty, sz, gx, gy);
    const Vec3 nBumped = normalized(Vec3{nx - gx, -ny - gy, nz});
    const float ndl = dot(nBumped, ctx.sun);
    const float lit = std::clamp(0.08f + 0.96f * std::max(0.0f, ndl + 0.06f) / 1.06f, 0.08f, 1.0f);
    const float limb = 0.58f + 0.42f * std::pow(std::max(0.0f, nz), 0.42f);
    Rgb8 col = lerpRgb(ctx.pal.bg, scaleRgb(albedo, limb), lit);
    const float f = 1.0f - nz;
    const float fres = f * f * f * (0.28f + 0.72f * std::clamp(ndl + 0.25f, 0.0f, 1.0f));
    const float atmStrength = ctx.desc.craters ? (fres * 0.22f) : (fres * 0.78f);
    return lerpRgb(col, ctx.desc.atmColor, std::clamp(atmStrength, 0.0f, 0.90f));
}

Vec3 ringWorldPt(float rad, float ang, float sinTilt, float cosTilt) noexcept {
    const float x0 = rad * std::cos(ang);
    const float z0 = rad * std::sin(ang);
    return Vec3{x0 * cosTilt, x0 * sinTilt, z0};
}

bool inPlanetShadow(Vec3 p, Vec3 sun) noexcept {
    const float t = dot(p, sun);
    if (t >= 0.0f) {
        return false;
    }
    const Vec3 closest = sub(p, scale(sun, t));
    return dot(closest, closest) < 0.96f;
}

Rgb8 ringBandColor(const PlanetDesc& planet, const HoloPalette& pal, float tau, bool isLaser) noexcept {
    if (isLaser) {
        return pal.warn;
    }
    const float k = std::clamp(tau / 2.2f, 0.0f, 1.0f);
    return lerpRgb(planet.bandColor, pal.primary, 0.22f + 0.55f * k);
}

void strokeRingHalf(HoloFb& fb, const OrthoCam25& cam, float rad, float sinTilt, float cosTilt,
                    Vec3 sun, bool front, Rgb8 rgb, float alpha, bool highlight, bool additive) {
    constexpr int kSteps = 84;
    ProjectedPt prev = cam.project(ringWorldPt(rad, 0.0f, sinTilt, cosTilt));
    for (int s = 1; s <= kSteps; ++s) {
        const float a = kTwoPi * static_cast<float>(s) / static_cast<float>(kSteps);
        const Vec3 wp = ringWorldPt(rad, a, sinTilt, cosTilt);
        const ProjectedPt cur = cam.project(wp);
        const bool isFront = (prev.depth + cur.depth) * 0.5f >= 0.0f;
        if (isFront == front) {
            const float effA = inPlanetShadow(wp, sun) ? (alpha * 0.22f) : alpha;
            fb.lineAA(prev.sx, prev.sy, cur.sx, cur.sy, rgb, highlight ? 1.25f : 0.85f,
                      highlight ? 2.8f : 0.0f, effA, highlight && additive);
        }
        prev = cur;
    }
}

void drawRingPass(HoloFb& fb, const OrthoCam25& cam, const PlanetDesc& planet,
                  std::span<const RingSample> rings, float laserRadiusNorm,
                  const HoloPalette& pal, Vec3 sun, bool front) {
    if (rings.empty()) {
        return;
    }
    const float sinT = std::sin(planet.axialTiltRad);
    const float cosT = std::cos(planet.axialTiltRad);
    const std::size_t n = rings.size();
    const std::size_t bands = std::min<std::size_t>(n, 84u);
    const bool add = !pal.light;
    for (std::size_t b = 0; b < bands; ++b) {
        const std::size_t idx = (bands <= 1u) ? 0u : (b * (n - 1u) / (bands - 1u));
        const RingSample& rs = rings[idx];
        if (rs.radiusNorm <= 0.1f) {
            continue;
        }
        const float op = std::max(std::clamp(1.0f - rs.transparency, 0.0f, 1.0f),
                                  std::clamp(rs.opticalDepth / 2.2f, 0.0f, 1.0f));
        const bool isLaser = laserRadiusNorm > 0.0f &&
                             std::fabs(rs.radiusNorm - laserRadiusNorm) < 0.035f;
        const float alpha = isLaser ? 0.96f : (0.10f + 0.72f * op);
        const Rgb8 col = ringBandColor(planet, pal, rs.opticalDepth, isLaser);
        strokeRingHalf(fb, cam, rs.radiusNorm, sinT, cosT, sun, front, col, alpha, isLaser, add);
    }
}

void drawOccultationLaser(HoloFb& fb, const OrthoCam25& cam, const PlanetDesc& planet,
                          float laserRadiusNorm, const HoloPalette& pal) {
    if (laserRadiusNorm <= 0.0f) {
        return;
    }
    const float sinT = std::sin(planet.axialTiltRad);
    const float cosT = std::cos(planet.axialTiltRad);
    const Vec3 hitW = ringWorldPt(laserRadiusNorm, 0.42f, sinT, cosT);
    const ProjectedPt hit = cam.project(hitW);
    const ProjectedPt src = cam.project(add(hitW, Vec3{0.85f, 1.35f, 0.25f}));
    const ProjectedPt dst = cam.project(add(hitW, Vec3{-0.65f, -1.05f, -0.20f}));
    const bool add = !pal.light;
    fb.lineAA(src.sx, src.sy, hit.sx, hit.sy, pal.warn, 1.2f, 3.8f, 0.96f, add);
    fb.lineAA(hit.sx, hit.sy, dst.sx, dst.sy, pal.secondary, 0.85f, 2.0f, 0.65f, add);
    fb.dotGlow(hit.sx, hit.sy, pal.text, 3.2f, 8.5f, 0.98f, add);
    fb.ringAA(hit.sx, hit.sy, 11.0f, pal.warn, 0.95f, 2.6f, 0.88f, add);
}

bool triIndicesValid(std::uint32_t i0, std::uint32_t i1, std::uint32_t i2,
                     std::size_t nVerts) noexcept {
    return i0 < nVerts && i1 < nVerts && i2 < nVerts;
}

void rasterIndexedHull(HoloFb& fb, std::span<const Vec3> verts,
                       std::span<const std::uint32_t> indices,
                       const std::vector<ProjectedPt>& proj, const RotAngles& ang,
                       Rgb8 hullRgb, Rgb8 wireRgb, float alphaScale) {
    if (alphaScale <= 0.01f) {
        return;
    }
    for (std::size_t i = 0; i + 2u < indices.size(); i += 3u) {
        const std::uint32_t i0 = indices[i];
        const std::uint32_t i1 = indices[i + 1u];
        const std::uint32_t i2 = indices[i + 2u];
        if (!triIndicesValid(i0, i1, i2, verts.size())) {
            continue;
        }
        const Vec3 rawN = cross(sub(verts[i1], verts[i0]), sub(verts[i2], verts[i0]));
        const Vec3 n = rotateVec(normalized(rawN), ang);
        const float fr = std::pow(std::clamp(1.0f - std::fabs(n.z), 0.0f, 1.0f), 3.0f);
        const float lm = std::clamp(std::fabs(-0.45f * n.x + 0.65f * n.y + 0.60f * n.z), 0.0f, 1.0f);
        const ProjVert a{proj[i0].sx, proj[i0].sy, proj[i0].depth, fr, lm};
        const ProjVert b{proj[i1].sx, proj[i1].sy, proj[i1].depth, fr, lm};
        const ProjVert c{proj[i2].sx, proj[i2].sy, proj[i2].depth, fr, lm};
        rasterGlassTri(fb, a, b, c, false, 1.0f, hullRgb, wireRgb, alphaScale);
    }
}

void strokeIndexedWire(HoloFb& fb, std::size_t nVerts, std::span<const std::uint32_t> indices,
                       const std::vector<ProjectedPt>& proj, Rgb8 wireRgb) {
    for (std::size_t i = 0; i + 2u < indices.size(); i += 3u) {
        const std::uint32_t i0 = indices[i];
        const std::uint32_t i1 = indices[i + 1u];
        const std::uint32_t i2 = indices[i + 2u];
        if (!triIndicesValid(i0, i1, i2, nVerts)) {
            continue;
        }
        fb.lineAAZ(proj[i0].sx, proj[i0].sy, proj[i0].depth,
                   proj[i1].sx, proj[i1].sy, proj[i1].depth, wireRgb, 0.65f, 0.88f, 0.05f, 0.16f);
        fb.lineAAZ(proj[i1].sx, proj[i1].sy, proj[i1].depth,
                   proj[i2].sx, proj[i2].sy, proj[i2].depth, wireRgb, 0.65f, 0.88f, 0.05f, 0.16f);
        fb.lineAAZ(proj[i2].sx, proj[i2].sy, proj[i2].depth,
                   proj[i0].sx, proj[i0].sy, proj[i0].depth, wireRgb, 0.65f, 0.88f, 0.05f, 0.16f);
    }
}

} // namespace

void renderParametricMesh3D(HoloFb& fb, ParametricMesh mesh,
                            const OrbitCamera& cam, float timeSec,
                            const HoloPalette& pal) {
    if (fb.empty()) {
        return;
    }
    if (mesh == ParametricMesh::Lorenz) {
        renderLorenz(fb, cam, timeSec, pal);
    } else if (mesh == ParametricMesh::DoubleHelix) {
        renderDoubleHelix(fb, cam, timeSec, pal);
    } else {
        renderBakedSurface(fb, mesh, cam, timeSec, pal);
    }
    drawGimbal3D(fb, cam, pal);
}

void renderIndexedMesh3D(HoloFb& fb, std::span<const Vec3> verts,
                         std::span<const std::uint32_t> indices,
                         const OrbitCamera& cam, Rgb8 hullRgb, Rgb8 wireRgb,
                         float glassAlpha) {
    if (fb.empty() || verts.empty() || indices.size() < 3u) {
        return;
    }
    const OrthoCam25 cam25 =
        OrthoCam25::fromOrbit(cam, static_cast<float>(fb.width()), static_cast<float>(fb.height()));
    const RotAngles ang = makeAngles(cam.yaw, cam.pitch);
    std::vector<ProjectedPt> proj(verts.size());
    for (std::size_t i = 0; i < verts.size(); ++i) {
        proj[i] = cam25.project(verts[i]);
    }
    fb.clearZBuf(false);
    const float alphaScale = std::clamp(glassAlpha * 2.2f, 0.0f, 2.0f);
    rasterIndexedHull(fb, verts, indices, proj, ang, hullRgb, wireRgb, alphaScale);
    strokeIndexedWire(fb, verts.size(), indices, proj, wireRgb);
}

void renderPlanetSphere3D(HoloFb& fb, const OrbitCamera& cam,
                          const PlanetDesc& desc, const HoloPalette& pal) {
    if (fb.empty()) {
        return;
    }
    const PlanetGeom g = makePlanetGeom(fb, cam, desc);
    Vec3 sun = normalized(desc.sunDir);
    if (length(sun) < 0.5f) {
        sun = normalized(Vec3{0.58f, 0.34f, 0.74f});
    }
    const PlanetShadeCtx ctx{
        desc, pal, sun,
        std::sin(desc.axialTiltRad), std::cos(desc.axialTiltRad),
        std::sin(cam.yaw), std::cos(cam.yaw),
    };
    const unsigned x0 = clampToDim(std::floor(g.cx - g.rEq - 1.5f), fb.width());
    const unsigned x1 = clampToDim(std::ceil(g.cx + g.rEq + 1.5f), fb.width());
    const unsigned y0 = clampToDim(std::floor(g.cy - g.rPol - 1.5f), fb.height());
    const unsigned y1 = clampToDim(std::ceil(g.cy + g.rPol + 1.5f), fb.height());
    const float invRx = 1.0f / g.rEq;
    const float invRy = 1.0f / g.rPol;
    const float edgeScale = std::min(g.rEq, g.rPol);
    for (unsigned y = y0; y < y1; ++y) {
        const float ny = (static_cast<float>(y) + 0.5f - g.cy) * invRy;
        const float ny2 = ny * ny;
        if (ny2 > 1.06f) {
            continue;
        }
        for (unsigned x = x0; x < x1; ++x) {
            const float nx = (static_cast<float>(x) + 0.5f - g.cx) * invRx;
            const float r2 = nx * nx + ny2;
            if (r2 > 1.06f) {
                continue;
            }
            const float r = std::sqrt(r2);
            const float cov = std::clamp((1.0f - r) * edgeScale + 0.5f, 0.0f, 1.0f);
            if (cov <= 0.01f) {
                continue;
            }
            const float nz = std::sqrt(std::max(0.0f, 1.0f - std::min(r2, 1.0f)));
            const Rgb8 col = shadePlanetPoint(ctx, nx, ny, nz);
            fb.blendOver(x, y, col, cov);
        }
    }
    if (!desc.craters && !desc.banded) {
        fb.ringAA(g.cx, g.cy, g.rEq + 0.5f, desc.atmColor, 0.9f, 3.2f, 0.52f, !pal.light);
    }
}

void renderPlanetaryRings3D(HoloFb& fb, const OrbitCamera& cam,
                            const PlanetDesc& planet,
                            std::span<const RingSample> rings,
                            float laserRadiusNorm, const HoloPalette& pal) {
    if (fb.empty()) {
        return;
    }
    const PlanetGeom g = makePlanetGeom(fb, cam, planet);
    const float dist = std::max(1.2f, cam.distance);
    const float perspD = std::max(2.6f, dist * 1.9f);
    const OrthoCam25 cam25(cam.yaw, std::clamp(cam.pitch, -1.25f, 1.25f), g.cx, g.cy, g.rEq, perspD);
    Vec3 sun = normalized(planet.sunDir);
    if (length(sun) < 0.5f) {
        sun = normalized(Vec3{0.58f, 0.34f, 0.74f});
    }
    drawRingPass(fb, cam25, planet, rings, laserRadiusNorm, pal, sun, false);
    renderPlanetSphere3D(fb, cam, planet, pal);
    drawRingPass(fb, cam25, planet, rings, laserRadiusNorm, pal, sun, true);
    drawOccultationLaser(fb, cam25, planet, laserRadiusNorm, pal);
}

} // namespace nuski::holo
