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
                      device const DrawPrim* prims [[buffer(0)]], constant Push& pc [[buffer(4)]]) {
    constexpr float2 quad[6] = {float2(0,0), float2(1,0), float2(1,1),
                                 float2(0,0), float2(1,1), float2(0,1)};
    float4 box = prims[iid].bounds;
    float2 pos = mix(box.xy - 1.0f, box.zw + 1.0f, quad[vid]);
    return {float4(pos / pc.viewport * float2(2,-2) + float2(-1,1), 0, 1), iid};
}

float4 unpackColor(uint c) {
    return float4(c & 255, (c >> 8) & 255, (c >> 16) & 255, c >> 24) / 255.0f;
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
    float d = boxDistance(pos, p.bounds, p.params);
    float4 fill = unpackColor(p.fill), aux = unpackColor(p.aux);
    float outer = sdfCoverage(d);
    if (param > 0) {
        float border = insetBorderCoverage(d, param);
        return fill * max(0.0f, outer - border) + aux * border;
    }
    if (flags & 1) fill = mix(fill, aux, saturate((pos.y - p.bounds.y) / (p.bounds.w - p.bounds.y)));
    return fill * outer;
}

fragment float4 psMain(Varying input [[stage_in]], device const DrawPrim* prims [[buffer(0)]],
                       device const ClipGpu* clips [[buffer(1)]], texture2d<float> masks [[texture(2)]],
                       texture2d<float> sprites [[texture(3)]], constant Push& pc [[buffer(4)]]) {
    constexpr sampler bilinear(coord::normalized, address::clamp_to_edge, filter::linear);
    constexpr sampler nearest(coord::normalized, address::clamp_to_edge, filter::nearest);
    DrawPrim p = prims[input.index];
    float2 pos = input.position.xy;
    float cov = clipCoverage(p.clipFlags & 65535, pos, clips);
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
        if (any(pos < p.bounds.xy) || any(pos >= p.bounds.zw)) discard_fragment();
        float2 uv = mix(r.xy, r.zw, (pos - p.bounds.xy) / (p.bounds.zw - p.bounds.xy));
        if (kind == 2) {
            float a = (flags & 2) ? masks.sample(bilinear, uv * pc.maskScale).r
                                  : masks.sample(nearest, uv * pc.maskScale).r;
            color *= (flags & 4) ? pow(a, 1.0f / 1.45f) : a;
        } else {
            color *= (flags & 2) ? sprites.sample(bilinear, uv * pc.spriteScale)
                                 : sprites.sample(nearest, uv * pc.spriteScale);
        }
    }
    return color * cov;
}
