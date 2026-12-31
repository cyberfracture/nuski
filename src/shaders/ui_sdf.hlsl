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
Texture2DArray<float4> masks : register(t2);
Texture2DArray<float4> sprites : register(t3);
SamplerState bilinear : register(s0);
SamplerState nearest : register(s1);
cbuffer Push : register(b0) {
    float2 viewport;
    float maskScale, spriteScale;
    uint columnBackground;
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
    float4 result;
    if (param > 0) {
        float border = coverage(insetBorderCoverage(d, param));
        result = quantize(fill * max(0.0f, outer - border)) + quantize(aux * border);
    } else {
        if (flags & 1) {
            float gy = ((flags & 32u) != 0u) ? (rel.y + h.y) : (pos.y - p.bounds.y);
            fill = byteLerp(fill, aux, gy / (p.bounds.w - p.bounds.y));
        }
        result = fill * outer;
    }
    return result;
}

float4 atlasTexel(Texture2DArray<float4> tex, uint page, int2 coord) {
    return tex.Load(int4(coord, int(page), 0));
}

float4 sampleAtlas(Texture2DArray<float4> tex, float2 uv, float scale, uint page, uint flags) {
    uint w, h, layers;
    tex.GetDimensions(w, h, layers);
    int side = int(w);
    float2 localTex = uv * scale * float(side);
    int2 last = int2(side - 1, side - 1);
    float4 result;
    if ((flags & 2u) == 0u) {
        result = atlasTexel(tex, page, clamp(int2(floor(localTex)), int2(0, 0), last));
    } else {
        // Software rounds the two horizontal samples before vertical interpolation.
        float2 xy = clamp(localTex - 0.5f, float2(0.0f, 0.0f), float2(last));
        int2 lo = int2(xy);
        int2 hi = min(lo + int2(1, 1), last);
        float2 f = xy - float2(lo);
        float4 a = byteLerp(atlasTexel(tex, page, lo), atlasTexel(tex, page, int2(hi.x, lo.y)), f.x);
        float4 b = byteLerp(atlasTexel(tex, page, int2(lo.x, hi.y)), atlasTexel(tex, page, hi), f.x);
        result = byteLerp(a, b, f.y);
    }
    return result;
}

float4 sampleAtlasTiled(Texture2DArray<float4> tex, float4 uvRect, float2 tilePhase, float scale, uint page, uint flags) {
    uint w, h, layers;
    tex.GetDimensions(w, h, layers);
    int side = int(w);
    float atlasScale = scale * float(side);
    int2 subOrigin = clamp(int2(floor(uvRect.xy * atlasScale + 0.5f)), int2(0, 0), int2(side - 1, side - 1));
    int2 subEnd = clamp(int2(floor(uvRect.zw * atlasScale + 0.5f)), subOrigin + int2(1, 1), int2(side, side));
    int2 subSize = subEnd - subOrigin;
    float2 localTex = tilePhase * float2(subSize);
    float4 result;
    if ((flags & 2u) == 0u) {
        int2 nearest = int2(floor(localTex));
        int2 wrapped = int2(sdfWrapTexel(nearest.x, subSize.x), sdfWrapTexel(nearest.y, subSize.y));
        result = atlasTexel(tex, page, subOrigin + wrapped);
    } else {
        float2 xy = localTex - 0.5f;
        float2 fl = floor(xy);
        int2 loRaw = int2(fl);
        int2 lo = int2(sdfWrapTexel(loRaw.x, subSize.x), sdfWrapTexel(loRaw.y, subSize.y));
        int2 hi = int2(sdfWrapTexel(loRaw.x + 1, subSize.x), sdfWrapTexel(loRaw.y + 1, subSize.y));
        float2 f = xy - fl;
        float4 a = byteLerp(atlasTexel(tex, page, subOrigin + lo), atlasTexel(tex, page, subOrigin + int2(hi.x, lo.y)), f.x);
        float4 b = byteLerp(atlasTexel(tex, page, subOrigin + int2(lo.x, hi.y)), atlasTexel(tex, page, subOrigin + hi), f.x);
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
        if (!(size.x > 0.0f && size.y > 0.0f)) discard;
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
            if (roundCov <= 0.0f) discard;
        } else if ((flags & 32u) != 0u) {
            if (any(localPx < 0.0f) || any(localPx >= size)) discard;
        } else {
            if (any(pos < p.bounds.xy) || any(pos >= p.bounds.zw)) discard;
        }
        if (kind == 2) {
            float2 uv = r.xy + (localPx / size) * (r.zw - r.xy);
            float a = sampleAtlas(masks, uv, maskScale, page, flags).r;
            color *= (flags & 4u) ? darken(a) : a;
        } else {
            float4 texSample;
            if ((flags & 64u) != 0u && p.aux0 > 0.0f && p.aux1 > 0.0f) {
                float2 rawTile = localPx / float2(p.aux0, p.aux1);
                float2 tilePhase = rawTile - floor(rawTile);
                texSample = any(isnan(tilePhase)) ? float4(0.0f, 0.0f, 0.0f, 0.0f)
                    : sampleAtlasTiled(sprites, r, tilePhase, spriteScale, page, flags);
            } else {
                float2 unit = localPx / size;
                if (roundedSprite) unit = clamp(unit, float2(0.0f, 0.0f), float2(1.0f, 1.0f));
                float2 uv = r.xy + unit * (r.zw - r.xy);
                texSample = sampleAtlas(sprites, uv, spriteScale, page, flags);
            }
            float4 tinted = color * texSample;
            color = roundedSprite ? quantize(tinted) * roundCov : tinted;
        }
    }
    return quantize(quantize(color) * coverage(cov));
}

// Plain fills have no outline, gradient, rotation or effective clip. Fetch the
// primitive per vertex and keep the original bounds for fractional coverage.
struct RectVertex {
    float4 position : SV_Position;
    nointerpolation float4 bounds : TEXCOORD0;
    nointerpolation float4 color : TEXCOORD1;
};

float4 rectPosition(uint vertexId, float2 lo, float2 hi) {
    uint v = vertexId % 6u;
    uint corner = v < 3u ? v : 6u - v;
    float2 pos = float2((corner & 1u) ? hi.x : lo.x, (corner & 2u) ? hi.y : lo.y);
    return float4(pos / viewport * float2(2,-2) + float2(-1,1), 0, 1);
}

RectVertex vsRect(uint vertexId : SV_VertexID) {
    DrawPrim p = prims[vertexId / 6u];
    RectVertex result;
    result.position = rectPosition(vertexId, max(floor(p.bounds.xy), 0), min(ceil(p.bounds.zw), viewport));
    result.bounds = p.bounds;
    result.color = unpackColor(p.fill);
    return result;
}

float4 psRect(RectVertex input) : SV_Target {
    float d = boxDistance(input.position.xy, input.bounds, float4(0, 0, 0, 0));
    return quantize(input.color * coverage(sdfCoverage(d)));
}

struct CellVertex {
    float4 position : SV_Position;
    nointerpolation float4 bounds : TEXCOORD0;
    nointerpolation float4 color : TEXCOORD1;
    nointerpolation float4 background : TEXCOORD2;
};

CellVertex vsCell(uint vertexId : SV_VertexID) {
    DrawPrim p = prims[vertexId / 6u];
    CellVertex result;
    result.position = rectPosition(vertexId, p.params.xy, p.params.zw);
    result.bounds = p.bounds;
    result.color = unpackColor(p.fill);
    result.background = unpackColor(p.aux);
    return result;
}

float4 psCell(CellVertex input) : SV_Target {
    float2 h = (input.bounds.zw - input.bounds.xy) * 0.5f;
    float2 q = abs(input.position.xy - input.bounds.xy - h) - h;
    float edge = max(q.x, q.y);
    [branch] if (abs(edge) >= 0.5f) return edge > 0 ? input.background : input.color;
    // Match sdRoundedBox at radius zero, including diagonal corner samples.
    float d = all(q > 0) ? length(q) : edge;
    // Both colors are opaque. Work in bytes, preserving the independent
    // rounding of the two terms without converting back and forth.
    float a = floor(saturate(0.5f - d) * 255 + 0.5f);
    float3 rgb = floor(input.color.rgb * a + 0.5f) +
                 floor(input.background.rgb * (255 - a) + 0.5f);
    return float4(rgb / 255.0f, 1);
}

// This pipeline binds D3dColumn records in place of DrawPrim records.
StructuredBuffer<uint4> columns : register(t0);

float4 vsColumns(uint id : SV_VertexID) : SV_Position {
    return float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, 0, 1);
}

float4 psColumns(float4 position : SV_Position) : SV_Target {
    uint4 data = columns[uint(position.x)];
    uint y = uint(position.y), top = data.x & 65535u, bottom = data.x >> 16;
    uint color = y == top ? data.y : (y == bottom ? data.w : data.z);
    return unpackColor(y >= top && y <= bottom ? color : columnBackground);
}
