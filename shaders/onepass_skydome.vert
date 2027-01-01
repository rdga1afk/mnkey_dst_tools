#version 460 core
// DE-395: full-screen triangle at depth 1 with the view direction coordinates of sky_kenshi.frag (the sky keeps only the pixels nothing was drawn on).
layout(location = 0) out vec2 vNDC;
void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2) * 2.0 - 1.0;
    vNDC = p;
    gl_Position = vec4(p, 1.0, 1.0);
}
