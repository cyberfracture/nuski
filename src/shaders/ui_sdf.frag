#version 450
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
layout(location = 1) in vec2 vPos;
layout(location = 0) out vec4 outColor;

vec4 unpackRgba(uint c) {
    return vec4(
        float(c & 0xFFu),
        float((c >> 8u) & 0xFFu),
        float((c >> 16u) & 0xFFu),
        float((c >> 24u) & 0xFFu)
    ) / 255.0;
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

void main() {
    DrawPrim p = prims[vPrimIdx];
    uint clipId = p.clip_flags & 0xFFFFu;
    uint flags = (p.clip_flags >> 16u) & 0xFFFFu;
    uint kind = p.kind_page_p & 0xFFu;
    float param = float((p.kind_page_p >> 16u) & 0xFFFFu) / 256.0;

    float clipCov = evalClip(clipId, vPos);
    if (clipCov <= 0.0) {
        discard;
    }

    vec4 fill = unpackRgba(p.fill_rgba);
    vec4 aux = unpackRgba(p.aux_rgba);
    vec4 col = vec4(0.0);

    if (kind == 0u) { // RoundedRect
        vec2 halfExt = (p.bounds.zw - p.bounds.xy) * 0.5;
        vec2 rel = vPos - (p.bounds.xy + halfExt);
        float d = sdRoundedBox(rel.x, rel.y, halfExt.x, halfExt.y,
                               p.params.x, p.params.y, p.params.z, p.params.w);
        float outer = sdfCoverage(d);
        if (param > 0.0) {
            float border = insetBorderCoverage(d, param);
            col = fill * max(0.0, outer - border) + aux * border;
        } else if ((flags & 1u) != 0u) {
            float t = clamp((vPos.y - p.bounds.y) / max(p.bounds.w - p.bounds.y, 1e-5), 0.0, 1.0);
            col = mix(fill, aux, t) * outer;
        } else {
            col = fill * outer;
        }
    } else if (kind == 1u) { // Shadow
        vec2 center = (p.bounds.xy + p.bounds.zw) * 0.5;
        vec2 rel = vPos - center;
        float cov = roundedBoxShadow(rel.x, rel.y, p.aux0, p.aux1,
                                     p.params.x, p.params.y, p.params.z, p.params.w, param);
        col = fill * cov;
    } else if (kind == 2u || kind == 3u) { // GlyphMask | SpriteRgba
        if (vPos.x < p.bounds.x || vPos.x >= p.bounds.z || vPos.y < p.bounds.y || vPos.y >= p.bounds.w) {
            discard;
        }
        vec2 local = (vPos - p.bounds.xy) / max(p.bounds.zw - p.bounds.xy, vec2(1e-5));
        vec2 uv = mix(p.params.xy, p.params.zw, local);
        if (kind == 2u) {
            float a = texture(uMaskAtlas, uv * pc.maskScale).r;
            if ((flags & 4u) != 0u) {
                a = pow(clamp(a, 0.0, 1.0), 1.0 / 1.45);
            }
            col = fill * a;
        } else {
            vec4 tex = texture(uSpriteAtlas, uv * pc.spriteScale);
            col = tex * fill;
        }
    } else if (kind == 4u) { // Capsule
        float d = sdCapsule(vPos.x, vPos.y, p.params.x, p.params.y, p.params.z, p.params.w, param);
        col = fill * sdfCoverage(d);
    }

    col *= clipCov;
    if (col.a <= 0.0) {
        discard;
    }
    outColor = col;
}
