#version 460 core
// One-pass renderer: the weather part of the install fog on sky pixels (post/fog.hlsl at the far clip: lerp(sky, fog colour, amount)), alpha blended over the dome, moons and clouds.
layout(std140, set=3, binding=0) uniform WeatherFogSky { vec4 colour; } u;
layout(location = 0) in vec2 vNDC;
layout(location = 0) out vec4 fragColor;
void main() { fragColor = u.colour; }
