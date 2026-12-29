#version 450
// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#define NUSKI_SDF_SHADER 1
#include "../../include/nuski/gfx/sdf_common.h"

struct DrawPrim {
    vec4 bounds;
    vec4 params;
    uint fill_rgba;
    uint aux_rgba;
    uint clip_flags;
    uint kind_page_p;
    uint semantic_id;
    float aux0;
    float aux1;
    uint reserved;
};

struct ClipGpu {
    vec4 box;
    vec4 radii;
    uint parent;
    uint pad0;
    uint pad1;
    uint pad2;
};

layout(std430, set = 0, binding = 0) readonly buffer PrimBuf {
    DrawPrim prims[];
};

layout(std430, set = 0, binding = 1) readonly buffer ClipBuf {
    ClipGpu clips[];
};

layout(set = 0, binding = 2) uniform sampler2D uMaskAtlas;
layout(set = 0, binding = 3) uniform sampler2D uSpriteAtlas;

layout(push_constant) uniform Push {
    vec2 viewport;
    float maskScale;
    float spriteScale;
} pc;

layout(location = 0) flat in uint vPrimIdx;
layout(location = 0) out vec4 outColor;

vec4 unpackRgba(uint c) {
    return vec4(
        float(c & 0xFFu),
        float((c >> 8u) & 0xFFu),
        float((c >> 16u) & 0xFFu),
        float((c >> 24u) & 0xFFu)
    ) / 255.0;
}

// glyphStemDarkening, four consecutive coverage bytes per word, low byte first.
const uint stemTable[64] = uint[64](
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
);

float darken(float a) {
    uint i = uint(floor(clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f));
    return float((stemTable[i >> 2u] >> ((i & 3u) * 8u)) & 255u) / 255.0f;
}

vec4 quantize(vec4 color) {
    return floor(color * 255.0f + 0.5f) / 255.0f;
}

float coverage(float value) {
    return floor(value * 255.0f + 0.5f) / 255.0f;
}

// The integer products and sums fit exactly in a float.
vec4 byteLerp(vec4 a, vec4 b, float u) {
    float t = floor(clamp(u, 0.0f, 1.0f) * 256.0f + 0.5f);
    a = floor(a * 255.0f + 0.5f);
    b = floor(b * 255.0f + 0.5f);
    return floor((a * (256.0f - t) + b * t + 128.0f) / 256.0f) / 255.0f;
}

float evalClip(uint id, vec2 p) {
    float cov = 1.0;
    for (int step = 0; step < 16 && id != 0u; ++step) {
        ClipGpu c = clips[id];
        if (p.x < c.box.x || p.x >= c.box.z || p.y < c.box.y || p.y >= c.box.w) {
            return 0.0;
        }
        if (any(greaterThan(c.radii, vec4(0.0)))) {
            vec2 halfExt = (c.box.zw - c.box.xy) * 0.5;
            vec2 rel = p - (c.box.xy + halfExt);
            float d = sdRoundedBox(rel.x, rel.y, halfExt.x, halfExt.y,
                                   c.radii.x, c.radii.y, c.radii.z, c.radii.w);
            cov = min(cov, sdfCoverage(d));
        }
        id = c.parent;
    }
    return cov;
}

vec4 atlasTexel(sampler2D tex, ivec2 coord) {
    return texelFetch(tex, coord, 0);
}

vec4 sampleAtlas(sampler2D tex, vec2 uv, float scale, uint page, uint flags) {
    int side = textureSize(tex, 0).x;
    vec2 localTex = uv * scale * float(side);
    ivec2 base = ivec2(0, int(page) * side);
    ivec2 last = ivec2(side - 1, side - 1);
    if ((flags & 2u) == 0u)
        return atlasTexel(tex, base + clamp(ivec2(floor(localTex)), ivec2(0, 0), last));

    // Software rounds the two horizontal samples before vertical interpolation.
    vec2 xy = clamp(localTex - 0.5f, vec2(0.0f, 0.0f), vec2(last));
    ivec2 lo = ivec2(xy);
    ivec2 hi = min(lo + ivec2(1, 1), last);
    vec2 f = xy - vec2(lo);
    vec4 a = byteLerp(atlasTexel(tex, base + lo), atlasTexel(tex, base + ivec2(hi.x, lo.y)), f.x);
    vec4 b = byteLerp(atlasTexel(tex, base + ivec2(lo.x, hi.y)), atlasTexel(tex, base + hi), f.x);
    return byteLerp(a, b, f.y);
}

vec4 sampleAtlasTiled(sampler2D tex, vec4 uvRect, vec2 tilePhase, float scale, uint page, uint flags) {
    int side = textureSize(tex, 0).x;
    float atlasScale = scale * float(side);
    ivec2 subOrigin = clamp(ivec2(floor(uvRect.xy * atlasScale + 0.5f)), ivec2(0), ivec2(side - 1));
    ivec2 subEnd = clamp(ivec2(floor(uvRect.zw * atlasScale + 0.5f)), subOrigin + ivec2(1), ivec2(side));
    ivec2 subSize = subEnd - subOrigin;
    ivec2 base = ivec2(subOrigin.x, int(page) * side + subOrigin.y);
    vec2 localTex = tilePhase * vec2(subSize);
    if ((flags & 2u) == 0u) {
        ivec2 nearest = ivec2(floor(localTex));
        ivec2 wrapped = ivec2(sdfWrapTexel(nearest.x, subSize.x), sdfWrapTexel(nearest.y, subSize.y));
        return atlasTexel(tex, base + wrapped);
    }
    vec2 xy = localTex - 0.5f;
    vec2 fl = floor(xy);
    ivec2 loRaw = ivec2(fl);
    ivec2 lo = ivec2(sdfWrapTexel(loRaw.x, subSize.x), sdfWrapTexel(loRaw.y, subSize.y));
    ivec2 hi = ivec2(sdfWrapTexel(loRaw.x + 1, subSize.x), sdfWrapTexel(loRaw.y + 1, subSize.y));
    vec2 f = xy - fl;
    vec4 a = byteLerp(atlasTexel(tex, base + lo), atlasTexel(tex, base + ivec2(hi.x, lo.y)), f.x);
    vec4 b = byteLerp(atlasTexel(tex, base + ivec2(lo.x, hi.y)), atlasTexel(tex, base + hi), f.x);
    return byteLerp(a, b, f.y);
}

vec4 rectangle(DrawPrim p, vec2 pos, float param, uint flags) {
    vec2 halfExt = (p.bounds.zw - p.bounds.xy) * 0.5;
    vec2 rel;
    if ((flags & 32u) != 0u) {
        vec2 delta = pos - (p.bounds.xy + p.bounds.zw) * 0.5;
        float c = unpackRotCos(p.reserved);
        float s = unpackRotSin(p.reserved);
        rel = vec2(invRotateX(delta.x, delta.y, c, s), invRotateY(delta.x, delta.y, c, s));
    } else {
        rel = pos - (p.bounds.xy + halfExt);
    }
    float d = sdRoundedBox(rel.x, rel.y, halfExt.x, halfExt.y,
                           p.params.x, p.params.y, p.params.z, p.params.w);
    vec4 fill = unpackRgba(p.fill_rgba), aux = unpackRgba(p.aux_rgba);
    float outer = coverage(sdfCoverage(d));
    if (param > 0.0) {
        float border = coverage(insetBorderCoverage(d, param));
        return quantize(fill * max(0.0, outer - border)) + quantize(aux * border);
    }
    if ((flags & 1u) != 0u) {
        float gy = ((flags & 32u) != 0u) ? (rel.y + halfExt.y) : (pos.y - p.bounds.y);
        fill = byteLerp(fill, aux, gy / (p.bounds.w - p.bounds.y));
    }
    return fill * outer;
}

vec4 atlasColor(DrawPrim p, vec2 pos, uint kind, uint page, uint flags, float param) {
    vec2 size = p.bounds.zw - p.bounds.xy;
    if (!(size.x > 0.0 && size.y > 0.0)) discard;
    vec2 halfExt = size * 0.5;
    vec2 localPx;
    vec2 rel;
    if ((flags & 32u) != 0u) {
        vec2 d = pos - (p.bounds.xy + p.bounds.zw) * 0.5;
        float c = unpackRotCos(p.reserved);
        float s = unpackRotSin(p.reserved);
        rel = vec2(invRotateX(d.x, d.y, c, s), invRotateY(d.x, d.y, c, s));
        localPx = rel + halfExt;
    } else {
        localPx = pos - p.bounds.xy;
        rel = localPx - halfExt;
    }

    bool roundedSprite = (kind == 3u) && ((flags & 128u) != 0u);
    float roundCov = 1.0;
    if (roundedSprite) {
        float r = sdfClamp(param, 0.0, min(halfExt.x, halfExt.y));
        roundCov = coverage(sdfCoverage(sdRoundedBox(rel.x, rel.y, halfExt.x, halfExt.y, r, r, r, r)));
        if (roundCov <= 0.0) discard;
    } else if ((flags & 32u) != 0u) {
        if (any(lessThan(localPx, vec2(0.0))) || any(greaterThanEqual(localPx, size))) discard;
    } else {
        if (any(lessThan(pos, p.bounds.xy)) || any(greaterThanEqual(pos, p.bounds.zw))) discard;
    }

    vec4 fill = unpackRgba(p.fill_rgba);
    if (kind == 2u) {
        vec2 uv = p.params.xy + (localPx / size) * (p.params.zw - p.params.xy);
        float a = sampleAtlas(uMaskAtlas, uv, pc.maskScale, page, flags).r;
        return fill * (((flags & 4u) != 0u) ? darken(a) : a);
    }

    vec4 texSample;
    if ((flags & 64u) != 0u && p.aux0 > 0.0 && p.aux1 > 0.0) {
        vec2 rawTile = localPx / vec2(p.aux0, p.aux1);
        vec2 tilePhase = rawTile - floor(rawTile);
        if (any(isnan(tilePhase))) return vec4(0.0);
        texSample = sampleAtlasTiled(uSpriteAtlas, p.params, tilePhase, pc.spriteScale, page, flags);
    } else {
        vec2 unit = localPx / size;
        if (roundedSprite) unit = clamp(unit, vec2(0.0), vec2(1.0));
        vec2 uv = p.params.xy + unit * (p.params.zw - p.params.xy);
        texSample = sampleAtlas(uSpriteAtlas, uv, pc.spriteScale, page, flags);
    }
    vec4 tinted = fill * texSample;
    return roundedSprite ? quantize(tinted) * roundCov : tinted;
}

void main() {
    vec2 pos = gl_FragCoord.xy;
    DrawPrim p = prims[vPrimIdx];
    uint clipId = p.clip_flags & 0xFFFFu;
    uint flags = (p.clip_flags >> 16u) & 0xFFFFu;
    uint kind = p.kind_page_p & 0xFFu;
    uint page = (p.kind_page_p >> 8u) & 0xFFu;
    float param = float((p.kind_page_p >> 16u) & 0xFFFFu) / 256.0;

    float clipCov = evalClip(clipId, pos);
    if (clipCov <= 0.0) {
        discard;
    }

    vec4 fill = unpackRgba(p.fill_rgba);
    vec4 col = vec4(0.0);
    if (kind == 0u) {
        col = rectangle(p, pos, param, flags);
    } else if (kind == 1u) { // Shadow
        vec2 center = (p.bounds.xy + p.bounds.zw) * 0.5;
        vec2 rel = pos - center;
        if ((flags & 32u) != 0u) {
            float c = unpackRotCos(p.reserved);
            float s = unpackRotSin(p.reserved);
            rel = vec2(invRotateX(rel.x, rel.y, c, s), invRotateY(rel.x, rel.y, c, s));
        }
        float cov = roundedBoxShadow(rel.x, rel.y, p.aux0, p.aux1,
                                     p.params.x, p.params.y, p.params.z, p.params.w, param);
        col = fill * coverage(cov);
    } else if (kind == 2u || kind == 3u) { // GlyphMask | SpriteRgba
        col = atlasColor(p, pos, kind, page, flags, param);
    } else if (kind == 4u) { // Capsule
        float d = sdCapsule(pos.x, pos.y, p.params.x, p.params.y, p.params.z, p.params.w, param);
        col = fill * coverage(sdfCoverage(d));
    }

    col = quantize(quantize(col) * coverage(clipCov));
    if (col.a <= 0.0) {
        discard;
    }
    outColor = col;
}
