#version 460 core
// DE-395: two-colour sky gradient by screen row.
layout(location = 0) out vec4 fragColor;
void main() {
    float t = clamp(gl_FragCoord.y / 1080.0, 0.0, 1.0);
    fragColor = vec4(mix(vec3(0.38, 0.50, 0.68), vec3(0.75, 0.70, 0.62), t), 1.0);
}
