#version 450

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

layout(std430, set = 0, binding = 0) readonly buffer PrimBuf {
    DrawPrim prims[];
};

layout(push_constant) uniform Push {
    vec2 viewport;    // width, height in physical px
    float maskScale;  // 2048.0 / maskPageSize
    float spriteScale;// 2048.0 / spritePageSize
} pc;

layout(location = 0) flat out uint vPrimIdx;
layout(location = 1) out vec2 vPos;

const vec2 kQuad[6] = vec2[6](
    vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(1.0, 1.0),
    vec2(0.0, 0.0), vec2(1.0, 1.0), vec2(0.0, 1.0)
);

void main() {
    uint idx = uint(gl_InstanceIndex);
    DrawPrim p = prims[idx];
    vec2 padMin = p.bounds.xy - vec2(1.0);
    vec2 padMax = p.bounds.zw + vec2(1.0);
    vec2 uv = kQuad[gl_VertexIndex];
    vec2 pos = mix(padMin, padMax, uv);
    vec2 ndc = (pos / pc.viewport) * 2.0 - vec2(1.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
    vPrimIdx = idx;
    vPos = pos;
}
