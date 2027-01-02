#pragma once
// Numbers handed to the install's waterVP / waterFP (water_live_gpu.cpp). Plain math, so the CPU test tools/tests/test_water_inputs.cpp can check them.
// All matrices are column-major. `vp` and every argument are in scene metres.
#include <monkey_dust/render/kenshi_water.h>

namespace md {

struct WaterInputs {
    float world[16] = {}, inv_world[16] = {}, wvp[16] = {};
    float cam_obj[4] = {}, scale[4] = {}, bounds[4] = {}, offset[3] = {};
    float quad_half = 1.f;      // half-size of the quad in the program's object space
    float far_clip = 0.f;       // `farClip` of waterFP
    float depth_far_m = 0.f;    // the depth map holds length(point - camera) in metres divided by this
};

inline void WaterMul(const float a[16], const float b[16], float out[16]) {
    for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r) { float s = 0.f; for (int k = 0; k < 4; ++k) s += a[k * 4 + r] * b[c * 4 + k]; out[c * 4 + r] = s; }
}

inline WaterInputs BuildWaterInputs(const float vp[16], const float cam[3], float abs_x, float abs_z, float water_y, float half_m, float view_units) {
    // The program works in the mesh's object space: a plane in real size in 0.1 m units under a node that only translates (here: centred under the camera).
    // scale 0.004, mapBounds, 4000 / 400 / invOpacity of waterFP are all in those units.
    constexpr float U = 10.f;   // units in a metre
    WaterInputs w;
    const float t[3] = { cam[0] * U, water_y * U, cam[2] * U };
    const float world[16] = { 1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  t[0], t[1], t[2], 1 };
    const float inv[16]   = { 1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  -t[0], -t[1], -t[2], 1 };
    const float to_metres[16] = { 1.f / U, 0, 0, 0,  0, 1.f / U, 0, 0,  0, 0, 1.f / U, 0,  0, 0, 0, 1 };
    for (int i = 0; i < 16; ++i) { w.world[i] = world[i]; w.inv_world[i] = inv[i]; }
    float vpu[16];
    WaterMul(vp, to_metres, vpu);
    WaterMul(vpu, world, w.wvp);
    w.cam_obj[1] = (cam[1] - water_y) * U; w.cam_obj[3] = 1.f;
    w.scale[0] = w.scale[1] = 0.004f;                                 // material water
    w.bounds[2] = w.bounds[3] = 2.f * kWaterMapBoundsUnits;           // the exe's -147456 .. 147456, our origin at the world corner
    w.offset[0] = abs_x * U; w.offset[2] = abs_z * U;
    w.quad_half = half_m * U;
    w.far_clip = view_units; w.depth_far_m = view_units / U;
    return w;
}

}   // namespace md
