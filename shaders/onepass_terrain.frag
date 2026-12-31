#version 460 core
#extension GL_GOOGLE_include_directive : require
#include "onepass_common.glsl"
// DE-395: terrain of the one-pass renderer. 1 layer picked by slope (R4: 1 diffuse + 1 normal) or 3 layers blended with the blend map
// (R4b: 3 diffuse + 3 normal + 1 blend map = 7 samples per pixel).
layout(set=2, binding=0) uniform sampler2DArray layerDiffuse;
layout(set=2, binding=1) uniform sampler2DArray layerNormal;
layout(set=2, binding=2) uniform sampler2D      blendMap;

layout(location=0) in vec3  vNormal;
layout(location=1) in vec2  vWorldPos;
layout(location=2) in float vWorldY;
layout(location=3) in float vDist;
layout(location=4) in float vIsSkirt;
layout(location=0) out vec4 fragColor;

void Layer(float layer, vec2 tiling, out vec3 c, out vec2 n) {
    vec2 k = tiling * 0.004;
    vec2 uv = vWorldPos * k;
    vec2 dx = dFdx(vWorldPos) * k, dy = dFdy(vWorldPos) * k;   // explicit gradients: a per-pixel layer switch must not break the mip level
    c = textureGrad(layerDiffuse, vec3(uv, layer), dx, dy).rgb;
    n = textureGrad(layerNormal, vec3(uv, layer), dx, dy).rg * 2.0 - 1.0;
}

void main() {
    int rung = int(u.to_sun.w);
    vec3 N = normalize(vNormal);
    vec3 c = vec3(0.45, 0.38, 0.28);
    if (rung >= 4) {
        vec2 n;
        if (u.tile2.z > 1.5) {
            vec3 c0, c1, c2; vec2 n0, n1, n2;
            Layer(0.0, u.tile.xy, c0, n0);
            Layer(1.0, u.tile2.xy, c1, n1);
            Layer(2.0, u.tile.zw, c2, n2);
            vec4 b = texture(blendMap, vWorldPos / 29491.2);
            float w2 = 1.0 - smoothstep(0.65, 0.80, N.y);
            float w1 = max(1.0 - smoothstep(0.85, 0.95, N.y), b.r) * (1.0 - w2);
            float w0 = 1.0 - w1 - w2;
            c = c0 * w0 + c1 * w1 + c2 * w2;
            n = n0 * w0 + n1 * w1 + n2 * w2;
        } else {
            bool cliff = N.y < 0.75;
            Layer(cliff ? 2.0 : 0.0, cliff ? u.tile.zw : u.tile.xy, c, n);
        }
        N = normalize(N + vec3(n.x, 0.0, n.y));
        c *= 0.99 + 0.01 * N.y;   // the normal samples are live from R4 on
    }
    if (rung >= 6) c *= u.amb_col.rgb + u.sun_col.rgb * max(dot(N, u.to_sun.xyz), 0.0);
    if (rung >= 7) c = FogTonemap(c, vec3(vWorldPos.x, vWorldY, vWorldPos.y));
    fragColor = vec4(c, 1.0);
}
