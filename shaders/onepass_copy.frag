#version 460 core
// DE-395 rung 1: one full-screen texture copy, texel for texel.
layout(set=2, binding=0) uniform sampler2D src;
layout(location = 0) out vec4 fragColor;
void main() { fragColor = texelFetch(src, ivec2(gl_FragCoord.xy) % textureSize(src, 0), 0); }
