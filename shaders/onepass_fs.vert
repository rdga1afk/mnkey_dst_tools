#version 460 core
// DE-395: full-screen triangle at depth 1 (the sky keeps only the pixels nothing was drawn on).
void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 1.0, 1.0);
}
