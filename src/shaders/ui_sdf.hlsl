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
Texture2D<float> masks : register(t2);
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
    float4 box = prims[instanceId].bounds;
    float2 pos = lerp(box.xy - 1, box.zw + 1, quad[vertexId]);
    Varying result;
    result.position = float4(pos / viewport * float2(2,-2) + float2(-1,1), 0, 1);
    result.index = instanceId;
    return result;
}

float4 unpackColor(uint c) {
    return float4(c & 255, (c >> 8) & 255, (c >> 16) & 255, c >> 24) / 255.0f;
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
    float outer = sdfCoverage(d);
    if (param > 0) {
        float border = insetBorderCoverage(d, param);
        return fill * max(0.0f, outer - border) + aux * border;
    }
    if (flags & 1) fill = lerp(fill, aux, saturate((pos.y - p.bounds.y) / (p.bounds.w - p.bounds.y)));
    return fill * outer;
}

float4 psMain(Varying input) : SV_Target {
    DrawPrim p = prims[input.index];
    float2 pos = input.position.xy;
    float cov = clipCoverage(p.clipFlags & 65535, pos);
    uint flags = p.clipFlags >> 16, kind = p.kindPageParam & 255;
    float param = float(p.kindPageParam >> 16) / 256.0f;
    float4 r = p.params;
    float4 color = unpackColor(p.fill);
    if (kind == 0) color = rectangle(p, pos, param, flags);
    else if (kind == 1) {
        float2 d = pos - (p.bounds.xy + p.bounds.zw) * 0.5f;
        color *= roundedBoxShadow(d.x, d.y, p.aux0, p.aux1, r.x, r.y, r.z, r.w, param);
    } else if (kind == 4) {
        color *= sdfCoverage(sdCapsule(pos.x, pos.y, r.x, r.y, r.z, r.w, param));
    } else {
        if (any(pos < p.bounds.xy) || any(pos >= p.bounds.zw)) discard;
        float2 uv = lerp(r.xy, r.zw, (pos - p.bounds.xy) / (p.bounds.zw - p.bounds.xy));
        if (kind == 2) {
            float a = (flags & 2) ? masks.SampleLevel(bilinear, uv * maskScale, 0)
                                  : masks.SampleLevel(nearest, uv * maskScale, 0);
            color *= (flags & 4) ? pow(a, 1.0f / 1.45f) : a;
        } else {
            color *= (flags & 2) ? sprites.SampleLevel(bilinear, uv * spriteScale, 0)
                                 : sprites.SampleLevel(nearest, uv * spriteScale, 0);
        }
    }
    return color * cov;
}
