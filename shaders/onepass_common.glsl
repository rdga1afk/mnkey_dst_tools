// DE-395: the one frame uniform of every onepass fragment program and the closed-form fog + fixed-exposure tonemap.
layout(std140, set=3, binding=0) uniform OnePassFrag {
    vec4 to_sun;    // xyz = direction to the sun, w = ladder rung
    vec4 sun_col;
    vec4 amb_col;
    vec4 cam_pos;   // xyz = absolute camera position
    vec4 tile;      // x, y = base layer tiling, z, w = cliff layer tiling
    vec4 tile2;     // x, y = slope layer tiling, z = ground layers sampled (1 or 3)
} u;

const vec3 kFogColor = vec3(0.62, 0.58, 0.50);

vec3 FogTonemap(vec3 c, vec3 pos) {
    float d = length(pos - u.cam_pos.xyz);
    float f = 1.0 - exp(-d * 0.00035 * exp(-max(pos.y - 100.0, 0.0) * 0.004));
    return 1.0 - exp(-mix(c, kFogColor, f) * 1.8);
}
