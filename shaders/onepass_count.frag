#version 460 core
// DE-395 A1: fragment counter: every shaded fragment blends 1/16 of white over the black target, value v = 1 - (15/16)^n.
layout(location = 0) out vec4 fragColor;
void main() { fragColor = vec4(1.0, 1.0, 1.0, 1.0 / 16.0); }
