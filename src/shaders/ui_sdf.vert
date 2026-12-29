#version 450
// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#define NUSKI_SDF_SHADER 1
#include "../../include/nuski/gfx/sdf_common.h"

struct DrawPrim {
    vec4 bounds;      // x0, y0, x1, y1 (physical px)
    vec4 params;      // radii / capsule endpoints / atlas uv
    uint fill_rgba;
    uint aux_rgba;
    uint clip_flags;  // low16: clip_id, high16: flags
    uint kind_page_p; // bits 0..7: kind, 8..15: atlas_page, 16..31: param_8_8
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

layout(push_constant) uniform Push {
    vec2 viewport;    // width, height in physical px
    float maskScale;  // 2048.0 / maskPageSize
    float spriteScale;// 2048.0 / spritePageSize
} pc;

layout(location = 0) flat out uint vPrimIdx;

const vec2 kQuad[6] = vec2[6](
    vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(1.0, 1.0),
    vec2(0.0, 0.0), vec2(1.0, 1.0), vec2(0.0, 1.0)
);

void main() {
    uint idx = uint(gl_InstanceIndex);
    DrawPrim p = prims[idx];
    vPrimIdx = idx;
    uint kind = p.kind_page_p & 0xFFu;
    uint flags = (p.clip_flags >> 16u) & 0xFFFFu;
    bool atlas = kind == 2u || kind == 3u;
    // min/max can select the finite operand when the other is NaN.
    bool invalid = any(isnan(p.bounds));
    vec4 b = p.bounds;
    if ((flags & 32u) != 0u && kind != 4u) {
        invalid = invalid || !(b.x < b.z && b.y < b.w);
        float c = unpackRotCos(p.reserved);
        float s = unpackRotSin(p.reserved);
        vec2 hw = (b.zw - b.xy) * 0.5;
        vec2 center = (b.xy + b.zw) * 0.5;
        vec2 rExt = vec2(rotatedHalfExtentX(hw.x, hw.y, c, s),
                         rotatedHalfExtentY(hw.x, hw.y, c, s));
        b = vec4(center - rExt, center + rExt);
    }
    bool exactAtlas = atlas && (flags & 160u) == 0u;
    vec2 qMin = exactAtlas ? floor(b.xy) : b.xy - vec2(1.0);
    vec2 qMax = exactAtlas ? ceil(b.zw) : b.zw + vec2(1.0);
    uint id = p.clip_flags & 0xFFFFu;
    for (int i = 0; i < 16 && id != 0u; ++i) {
        ClipGpu c = clips[id];
        invalid = invalid || any(isnan(c.box));
        qMin = max(qMin, floor(c.box.xy));
        qMax = min(qMax, ceil(c.box.zw));
        id = c.parent;
    }
    qMin = max(qMin, vec2(0.0));
    qMax = min(qMax, pc.viewport);
    if (invalid || !(qMin.x < qMax.x && qMin.y < qMax.y)) {
        gl_Position = vec4(2.0, 2.0, 0.0, 1.0);
        return;
    }
    vec2 pos = mix(qMin, qMax, kQuad[gl_VertexIndex]);
    vec2 ndc = (pos / pc.viewport) * 2.0 - vec2(1.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
}
