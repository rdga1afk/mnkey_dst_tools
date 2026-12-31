#version 460 core
#extension GL_GOOGLE_include_directive : require
#include "onepass_common.glsl"
// DE-395 R13: cut-out building batches; the same three textures and layer selection as prop.frag, one sample from the layer's texture each.
// MD_ONEPASS_ALPHA=1: alpha materials are cut here as in prop.frag, normal-map cut-outs by onepass_hub_cut.frag; without it every part is drawn solid.
layout(set=2, binding=0) uniform sampler2DArray tex_rock;
layout(set=2, binding=1) uniform sampler2DArray tex_veg;
layout(set=2, binding=2) uniform sampler2D      tex_custom;
layout(set=2, binding=3) uniform sampler2D      tex_nrm;

layout(location = 0) in vec3  vNormal;
layout(location = 1) in vec2  vUV;
layout(location = 2) in float vLayer;
layout(location = 3) in vec3  vWorld;
layout(location = 0) out vec4 fragColor;

void main() {
    if (texture(tex_nrm, vUV).a < clamp(vLayer - 2.0, 0.0, 1.0)) discard;   // prop_cut.frag: the layer carries 2 + threshold
    int rung = int(u.to_sun.w);
    vec3 c = vec3(0.55, 0.50, 0.42);
    if (rung >= 5) {
        if (vLayer > 1.5) {
            vec4 t = texture(tex_custom, vUV);
            c = t.rgb;
        } else if (vLayer > 0.5) c = texture(tex_veg, vec3(vUV, 0.0)).rgb;
        else c = texture(tex_rock, vec3(vUV, 0.0)).rgb;
    }
    if (rung >= 6) c *= u.amb_col.rgb + u.sun_col.rgb * max(dot(normalize(vNormal), u.to_sun.xyz), 0.0);
    if (rung >= 7) c = FogTonemap(c, vWorld);
    fragColor = vec4(c, 1.0);
}
