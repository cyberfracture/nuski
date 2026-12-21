// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#define NUSKI_SDF_SHADER 1
#include "../../include/nuski/gfx/sdf_common.h"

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

StructuredBuffer<DrawPrim> prims : register(t0);
StructuredBuffer<ClipGpu> clips : register(t1);
Texture2D<float4> masks : register(t2);
Texture2D<float4> sprites : register(t3);
SamplerState bilinear : register(s0);
SamplerState nearest : register(s1);
cbuffer Push : register(b0) {
    float2 viewport;
    float maskScale, spriteScale;
};

struct Varying {
    float4 position : SV_Position;
    nointerpolation uint index : TEXCOORD0;
};

Varying vsMain(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID) {
    static const float2 quad[6] = {float2(0,0), float2(1,0), float2(1,1),
                                   float2(0,0), float2(1,1), float2(0,1)};
    DrawPrim p = prims[instanceId];
    uint kind = p.kindPageParam & 0xFFu;
    bool atlas = kind == 2u || kind == 3u;
    // min/max can select the finite operand when the other is NaN.
    bool invalid = any(isnan(p.bounds));
    float2 qMin = atlas ? floor(p.bounds.xy) : p.bounds.xy - 1.0f;
    float2 qMax = atlas ? ceil(p.bounds.zw) : p.bounds.zw + 1.0f;
    uint id = p.clipFlags & 0xFFFFu;
    [loop] for (int i = 0; i < 16 && id != 0u; ++i) {
        ClipGpu c = clips[id];
        invalid = invalid || any(isnan(c.box));
        qMin = max(qMin, floor(c.box.xy));
        qMax = min(qMax, ceil(c.box.zw));
        id = c.parent;
    }
    qMin = max(qMin, float2(0, 0));
    qMax = min(qMax, viewport);
    Varying result;
    result.index = instanceId;
    if (invalid || !(qMin.x < qMax.x && qMin.y < qMax.y)) {
        result.position = float4(2, 2, 0, 1);
        return result;
    }
    float2 pos = lerp(qMin, qMax, quad[vertexId]);
    result.position = float4(pos / viewport * float2(2,-2) + float2(-1,1), 0, 1);
    return result;
}

float4 unpackColor(uint c) {
    return float4(c & 255, (c >> 8) & 255, (c >> 16) & 255, c >> 24) / 255.0f;
}

// glyphStemDarkening, four consecutive coverage bytes per word, low byte first.
static const uint stemTable[64] = {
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

float clipCoverage(uint id, float2 pos) {
    float cov = 1;
    [loop] for (int i = 0; i < 16 && id != 0; ++i) {
        ClipGpu c = clips[id];
        if (any(pos < c.box.xy) || any(pos >= c.box.zw)) return 0;
        if (any(c.radii > 0)) cov = min(cov, sdfCoverage(boxDistance(pos, c.box, c.radii)));
        id = c.parent;
    }
    return cov;
}

float4 rectangle(DrawPrim p, float2 pos, float param, uint flags) {
    float d = boxDistance(pos, p.bounds, p.params);
    float4 fill = unpackColor(p.fill), aux = unpackColor(p.aux);
    float outer = coverage(sdfCoverage(d));
    float4 result;
    if (param > 0) {
        float border = coverage(insetBorderCoverage(d, param));
        result = quantize(fill * max(0.0f, outer - border)) + quantize(aux * border);
    } else {
        if (flags & 1) fill = byteLerp(fill, aux, (pos.y - p.bounds.y) / (p.bounds.w - p.bounds.y));
        result = fill * outer;
    }
    return result;
}

float4 atlasTexel(Texture2D<float4> tex, int2 coord) {
    return tex.Load(int3(coord, 0));
}

float4 sampleAtlas(Texture2D<float4> tex, float2 uv, float scale, uint page, uint flags) {
    uint w, h;
    tex.GetDimensions(w, h);
    int side = int(w);
    float2 localTex = uv * scale * float(side);
    int2 base = int2(0, int(page) * side);
    int2 last = int2(side - 1, side - 1);
    float4 result;
    if ((flags & 2u) == 0u) {
        result = atlasTexel(tex, base + clamp(int2(floor(localTex)), int2(0, 0), last));
    } else {
        // Software rounds the two horizontal samples before vertical interpolation.
        float2 xy = clamp(localTex - 0.5f, float2(0.0f, 0.0f), float2(last));
        int2 lo = int2(xy);
        int2 hi = min(lo + int2(1, 1), last);
        float2 f = xy - float2(lo);
        float4 a = byteLerp(atlasTexel(tex, base + lo), atlasTexel(tex, base + int2(hi.x, lo.y)), f.x);
        float4 b = byteLerp(atlasTexel(tex, base + int2(lo.x, hi.y)), atlasTexel(tex, base + hi), f.x);
        result = byteLerp(a, b, f.y);
    }
    return result;
}

float4 psMain(Varying input) : SV_Target {
    DrawPrim p = prims[input.index];
    float2 pos = input.position.xy;
    float cov = clipCoverage(p.clipFlags & 65535, pos);
    uint flags = p.clipFlags >> 16, kind = p.kindPageParam & 255;
    uint page = (p.kindPageParam >> 8) & 255;
    float param = float(p.kindPageParam >> 16) / 256.0f;
    float4 r = p.params;
    float4 color = unpackColor(p.fill);
    if (kind == 0) color = rectangle(p, pos, param, flags);
    else if (kind == 1) {
        float2 d = pos - (p.bounds.xy + p.bounds.zw) * 0.5f;
        color *= coverage(roundedBoxShadow(d.x, d.y, p.aux0, p.aux1, r.x, r.y, r.z, r.w, param));
    } else if (kind == 4) {
        color *= coverage(sdfCoverage(sdCapsule(pos.x, pos.y, r.x, r.y, r.z, r.w, param)));
    } else {
        if (any(pos < p.bounds.xy) || any(pos >= p.bounds.zw)) discard;
        float2 uv = r.xy + ((pos - p.bounds.xy) / (p.bounds.zw - p.bounds.xy)) * (r.zw - r.xy);
        if (kind == 2) {
            float a = sampleAtlas(masks, uv, maskScale, page, flags).r;
            color *= (flags & 4u) ? darken(a) : a;
        } else {
            color *= sampleAtlas(sprites, uv, spriteScale, page, flags);
        }
    }
    return quantize(quantize(color) * coverage(cov));
}
