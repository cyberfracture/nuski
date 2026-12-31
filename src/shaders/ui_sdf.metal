// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <metal_stdlib>
#include "../../include/nuski/gfx/sdf_common.h"
using namespace metal;

struct DrawPrim {
    float4 bounds, params;
    uint fill, aux, clipFlags, kindPageParam, semanticId;
    float aux0, aux1;
    uint reserved;
};
struct ClipGpu {
    float4 box, radii;
    uint parent, pad0, pad1, pad2;
};
struct Push { float2 viewport; float maskScale, spriteScale; };
struct Varying {
    float4 position [[position]];
    uint index [[flat]];
};
static_assert(sizeof(DrawPrim) == 64 && sizeof(ClipGpu) == 48, "SDF ABI");

vertex Varying vsMain(uint vid [[vertex_id]], uint iid [[instance_id]],
                      device const DrawPrim* prims [[buffer(0)]],
                      device const ClipGpu* clips [[buffer(1)]], constant Push& pc [[buffer(4)]]) {
    constexpr float2 quad[6] = {float2(0,0), float2(1,0), float2(1,1),
                                 float2(0,0), float2(1,1), float2(0,1)};
    DrawPrim p = prims[iid];
    uint kind = p.kindPageParam & 0xFFu;
    uint flags = (p.clipFlags >> 16u) & 0xFFFFu;
    bool atlas = kind == 2u || kind == 3u;
    // min/max can select the finite operand when the other is NaN.
    bool invalid = any(isnan(p.bounds));
    float4 b = p.bounds;
    if ((flags & 32u) != 0u && kind != 4u) {
        invalid = invalid || !(b.x < b.z && b.y < b.w);
        float c = unpackRotCos(p.reserved);
        float s = unpackRotSin(p.reserved);
        float2 hw = (b.zw - b.xy) * 0.5f;
        float2 center = (b.xy + b.zw) * 0.5f;
        float2 rExt = float2(rotatedHalfExtentX(hw.x, hw.y, c, s),
                             rotatedHalfExtentY(hw.x, hw.y, c, s));
        b = float4(center - rExt, center + rExt);
    }
    bool exactAtlas = atlas && (flags & 160u) == 0u;
    float2 qMin = exactAtlas ? floor(b.xy) : b.xy - 1.0f;
    float2 qMax = exactAtlas ? ceil(b.zw) : b.zw + 1.0f;
    uint id = p.clipFlags & 0xFFFFu;
    for (int i = 0; i < 16 && id != 0u; ++i) {
        ClipGpu c = clips[id];
        invalid = invalid || any(isnan(c.box));
        qMin = max(qMin, floor(c.box.xy));
        qMax = min(qMax, ceil(c.box.zw));
        id = c.parent;
    }
    qMin = max(qMin, float2(0, 0));
    qMax = min(qMax, pc.viewport);
    if (invalid || !(qMin.x < qMax.x && qMin.y < qMax.y)) return {float4(2, 2, 0, 1), iid};
    float2 pos = mix(qMin, qMax, quad[vid]);
    return {float4(pos / pc.viewport * float2(2,-2) + float2(-1,1), 0, 1), iid};
}

float4 unpackColor(uint c) {
    return float4(c & 255, (c >> 8) & 255, (c >> 16) & 255, c >> 24) / 255.0f;
}

// glyphStemDarkening, four consecutive coverage bytes per word, low byte first.
constant uint stemTable[64] = {
    0x0c090600u, 0x1513110fu, 0x1d1b1917u, 0x2422211fu,
    0x2b292726u, 0x312f2e2cu, 0x36353332u, 0x3c3a3938u,
    0x41403e3du, 0x46454342u, 0x4b4a4847u, 0x4f4e4d4cu,
    0x54535251u, 0x59575655u, 0x5d5c5b5au, 0x61605f5eu,
    0x65646362u, 0x6a696866u, 0x6e6d6c6bu, 0x7271706fu,
    0x76757473u, 0x79797877u, 0x7d7c7b7au, 0x81807f7eu,
    0x85848382u, 0x88888786u, 0x8c8b8a89u, 0x908f8e8du,
    0x93929191u, 0x97969594u, 0x9a999898u, 0x9e9d9c9bu,
    0xa1a09f9fu, 0xa4a4a3a2u, 0xa8a7a6a5u, 0xabaaa9a9u,
    0xaeaeadacu, 0xb2b1b0afu, 0xb5b4b3b2u, 0xb8b7b7b6u,
    0xbbbabab9u, 0xbebebdbcu, 0xc2c1c0bfu, 0xc5c4c3c2u,
    0xc8c7c6c5u, 0xcbcac9c9u, 0xcecdccccu, 0xd1d0cfcfu,
    0xd4d3d2d2u, 0xd7d6d5d5u, 0xdad9d8d8u, 0xdddcdbdbu,
    0xe0dfdedeu, 0xe3e2e1e1u, 0xe6e5e4e3u, 0xe8e8e7e6u,
    0xebebeae9u, 0xeeededecu, 0xf1f0f0efu, 0xf4f3f2f2u,
    0xf7f6f5f5u, 0xf9f9f8f7u, 0xfcfcfbfau, 0xfffefefdu
};

float darken(float a) {
    uint i = uint(floor(clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f));
    return float((stemTable[i >> 2u] >> ((i & 3u) * 8u)) & 255u) / 255.0f;
}

float4 quantize(float4 color) {
    return floor(color * 255.0f + 0.5f) / 255.0f;
}

float coverage(float value) {
    return floor(value * 255.0f + 0.5f) / 255.0f;
}

// The integer products and sums fit exactly in a float.
float4 byteLerp(float4 a, float4 b, float u) {
    float t = floor(clamp(u, 0.0f, 1.0f) * 256.0f + 0.5f);
    a = floor(a * 255.0f + 0.5f);
    b = floor(b * 255.0f + 0.5f);
    return floor((a * (256.0f - t) + b * t + 128.0f) / 256.0f) / 255.0f;
}

float boxDistance(float2 pos, float4 box, float4 r) {
    float2 h = (box.zw - box.xy) * 0.5f;
    float2 d = pos - box.xy - h;
    return sdRoundedBox(d.x, d.y, h.x, h.y, r.x, r.y, r.z, r.w);
}

float clipCoverage(uint id, float2 pos, device const ClipGpu* clips) {
    float cov = 1;
    for (int i = 0; i < 16 && id != 0; ++i) {
        ClipGpu c = clips[id];
        if (any(pos < c.box.xy) || any(pos >= c.box.zw)) return 0;
        if (any(c.radii > 0.0f)) cov = min(cov, sdfCoverage(boxDistance(pos, c.box, c.radii)));
        id = c.parent;
    }
    return cov;
}

float4 rectangle(DrawPrim p, float2 pos, float param, uint flags) {
    float2 h = (p.bounds.zw - p.bounds.xy) * 0.5f;
    float2 rel;
    if ((flags & 32u) != 0u) {
        float2 delta = pos - (p.bounds.xy + p.bounds.zw) * 0.5f;
        float c = unpackRotCos(p.reserved);
        float s = unpackRotSin(p.reserved);
        rel = float2(invRotateX(delta.x, delta.y, c, s), invRotateY(delta.x, delta.y, c, s));
    } else {
        rel = pos - p.bounds.xy - h;
    }
    float d = sdRoundedBox(rel.x, rel.y, h.x, h.y, p.params.x, p.params.y, p.params.z, p.params.w);
    float4 fill = unpackColor(p.fill), aux = unpackColor(p.aux);
    float outer = coverage(sdfCoverage(d));
    if (param > 0) {
        float border = coverage(insetBorderCoverage(d, param));
        return quantize(fill * max(0.0f, outer - border)) + quantize(aux * border);
    }
    if (flags & 1) {
        float gy = ((flags & 32u) != 0u) ? (rel.y + h.y) : (pos.y - p.bounds.y);
        fill = byteLerp(fill, aux, gy / (p.bounds.w - p.bounds.y));
    }
    return fill * outer;
}

float4 atlasTexel(texture2d<float> tex, int2 coord) {
    return tex.read(uint2(coord));
}

float4 sampleAtlas(texture2d<float> tex, float2 uv, float scale, uint page, uint flags) {
    int side = int(tex.get_width());
    float2 localTex = uv * scale * float(side);
    int2 base = int2(0, int(page) * side);
    int2 last = int2(side - 1, side - 1);
    if ((flags & 2u) == 0u)
        return atlasTexel(tex, base + clamp(int2(floor(localTex)), int2(0, 0), last));

    // Software rounds the two horizontal samples before vertical interpolation.
    float2 xy = clamp(localTex - 0.5f, float2(0.0f, 0.0f), float2(last));
    int2 lo = int2(xy);
    int2 hi = min(lo + int2(1, 1), last);
    float2 f = xy - float2(lo);
    float4 a = byteLerp(atlasTexel(tex, base + lo), atlasTexel(tex, base + int2(hi.x, lo.y)), f.x);
    float4 b = byteLerp(atlasTexel(tex, base + int2(lo.x, hi.y)), atlasTexel(tex, base + hi), f.x);
    return byteLerp(a, b, f.y);
}

float4 sampleAtlasTiled(texture2d<float> tex, float4 uvRect, float2 tilePhase, float scale, uint page, uint flags) {
    int side = int(tex.get_width());
    float atlasScale = scale * float(side);
    int2 subOrigin = clamp(int2(floor(uvRect.xy * atlasScale + 0.5f)), int2(0), int2(side - 1));
    int2 subEnd = clamp(int2(floor(uvRect.zw * atlasScale + 0.5f)), subOrigin + int2(1), int2(side));
    int2 subSize = subEnd - subOrigin;
    int2 base = int2(subOrigin.x, int(page) * side + subOrigin.y);
    float2 localTex = tilePhase * float2(subSize);
    if ((flags & 2u) == 0u) {
        int2 nearest = int2(floor(localTex));
        int2 wrapped = int2(sdfWrapTexel(nearest.x, subSize.x), sdfWrapTexel(nearest.y, subSize.y));
        return atlasTexel(tex, base + wrapped);
    }
    float2 xy = localTex - 0.5f;
    float2 fl = floor(xy);
    int2 loRaw = int2(fl);
    int2 lo = int2(sdfWrapTexel(loRaw.x, subSize.x), sdfWrapTexel(loRaw.y, subSize.y));
    int2 hi = int2(sdfWrapTexel(loRaw.x + 1, subSize.x), sdfWrapTexel(loRaw.y + 1, subSize.y));
    float2 f = xy - fl;
    float4 a = byteLerp(atlasTexel(tex, base + lo), atlasTexel(tex, base + int2(hi.x, lo.y)), f.x);
    float4 b = byteLerp(atlasTexel(tex, base + int2(lo.x, hi.y)), atlasTexel(tex, base + hi), f.x);
    return byteLerp(a, b, f.y);
}

fragment float4 psMain(Varying input [[stage_in]], device const DrawPrim* prims [[buffer(0)]],
                       device const ClipGpu* clips [[buffer(1)]], texture2d<float> masks [[texture(2)]],
                       texture2d<float> sprites [[texture(3)]], constant Push& pc [[buffer(4)]]) {
    DrawPrim p = prims[input.index];
    float2 pos = input.position.xy;
    float cov = clipCoverage(p.clipFlags & 65535, pos, clips);
    uint flags = p.clipFlags >> 16, kind = p.kindPageParam & 255;
    uint page = (p.kindPageParam >> 8) & 255;
    float param = float(p.kindPageParam >> 16) / 256.0f;
    float4 r = p.params;
    float4 color = unpackColor(p.fill);
    if (kind == 0) color = rectangle(p, pos, param, flags);
    else if (kind == 1) {
        float2 d = pos - (p.bounds.xy + p.bounds.zw) * 0.5f;
        if ((flags & 32u) != 0u) {
            float c = unpackRotCos(p.reserved);
            float s = unpackRotSin(p.reserved);
            d = float2(invRotateX(d.x, d.y, c, s), invRotateY(d.x, d.y, c, s));
        }
        color *= coverage(roundedBoxShadow(d.x, d.y, p.aux0, p.aux1, r.x, r.y, r.z, r.w, param));
    } else if (kind == 4) {
        color *= coverage(sdfCoverage(sdCapsule(pos.x, pos.y, r.x, r.y, r.z, r.w, param)));
    } else {
        float2 size = p.bounds.zw - p.bounds.xy;
        if (!(size.x > 0.0f && size.y > 0.0f)) discard_fragment();
        float2 halfExt = size * 0.5f;
        float2 localPx;
        float2 rel;
        if ((flags & 32u) != 0u) {
            float2 d = pos - (p.bounds.xy + p.bounds.zw) * 0.5f;
            float c = unpackRotCos(p.reserved);
            float s = unpackRotSin(p.reserved);
            rel = float2(invRotateX(d.x, d.y, c, s), invRotateY(d.x, d.y, c, s));
            localPx = rel + halfExt;
        } else {
            localPx = pos - p.bounds.xy;
            rel = localPx - halfExt;
        }
        bool roundedSprite = (kind == 3u) && ((flags & 128u) != 0u);
        float roundCov = 1.0f;
        if (roundedSprite) {
            float rad = sdfClamp(param, 0.0f, min(halfExt.x, halfExt.y));
            roundCov = coverage(sdfCoverage(sdRoundedBox(rel.x, rel.y, halfExt.x, halfExt.y, rad, rad, rad, rad)));
            if (roundCov <= 0.0f) discard_fragment();
        } else if ((flags & 32u) != 0u) {
            if (any(localPx < 0.0f) || any(localPx >= size)) discard_fragment();
        } else {
            if (any(pos < p.bounds.xy) || any(pos >= p.bounds.zw)) discard_fragment();
        }
        if (kind == 2) {
            float2 uv = r.xy + (localPx / size) * (r.zw - r.xy);
            float a = sampleAtlas(masks, uv, pc.maskScale, page, flags).r;
            color *= (flags & 4u) ? darken(a) : a;
        } else {
            float4 texSample;
            if ((flags & 64u) != 0u && p.aux0 > 0.0f && p.aux1 > 0.0f) {
                float2 rawTile = localPx / float2(p.aux0, p.aux1);
                float2 tilePhase = rawTile - floor(rawTile);
                texSample = any(isnan(tilePhase)) ? float4(0.0f)
                    : sampleAtlasTiled(sprites, r, tilePhase, pc.spriteScale, page, flags);
            } else {
                float2 unit = localPx / size;
                if (roundedSprite) unit = clamp(unit, float2(0.0f), float2(1.0f));
                float2 uv = r.xy + unit * (r.zw - r.xy);
                texSample = sampleAtlas(sprites, uv, pc.spriteScale, page, flags);
            }
            float4 tinted = color * texSample;
            color = roundedSprite ? quantize(tinted) * roundCov : tinted;
        }
    }
    return quantize(quantize(color) * coverage(cov));
}

// Opaque, pixel-aligned, CPU-clipped fills need no per-fragment SDF or texture reads.
struct SolidRect {
    ushort2 lo, hi;
    uint color;
};
static_assert(sizeof(SolidRect) == 12, "SolidRect ABI");
struct SolidVertex {
    float4 position [[position]];
    half4 color [[flat]];
};
vertex SolidVertex vsSolid(uint vid [[vertex_id]], uint iid [[instance_id]],
                           device const SolidRect* rects [[buffer(0)]],
                           constant Push& pc [[buffer(4)]]) {
    SolidRect r = rects[iid];
    float2 pos = float2((vid & 1u) ? r.hi.x : r.lo.x, (vid & 2u) ? r.hi.y : r.lo.y);
    float2 ndc = pos / pc.viewport * float2(2, -2) + float2(-1, 1);
    return {float4(ndc, 0, 1), half4(unpackColor(r.color))};
}
fragment half4 psSolid(SolidVertex v [[stage_in]]) { return v.color; }
