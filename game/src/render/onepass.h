#pragma once
// DE-395 (PR #234, 8239254808): measuring renderer. One render pass, one colour target + D32, straight to the swapchain at scale 1.0.
// MD_ONEPASS=1 replaces the frame; MD_ONEPASS_RUNG=0..8 picks the ladder rung (default 8):
// 0 clear + present, 1 + one full-screen texture copy (stand-alone, not part of 2..8), 2 terrain + buildings flat, 3 front-to-back + buildings first,
// 4 ground textures (MD_ONEPASS_LAYERS=1: 2 samples; default 3 layers + blend map, 7 samples), 5 building textures, 6 light, 7 fog + tonemap, 8 sky, 10 the ground drawn by the install's terrain program,
// 11 = 10 lit by the install's main light.
struct MdCamera;
struct SDL_GPUCommandBuffer;
struct SDL_GPURenderPass;
namespace md::npcskin { struct Frame; }

namespace onepass {
bool Enabled();
// DE-395 measurement: counts swapchain acquisitions of either path (printed every 100), so that empty frames cannot hide in wall times
void CountAcquire(bool got);
// MD_WAIT_SWAPCHAIN=1 (default off): the normal path waits for a swapchain image instead of running a frame without one
bool WaitSwapchain();
// the NPCs of the normal path: prepare uploads their bones and visible lists into cmd (outside a pass), fill describes the draws
// ui_prepare / ui_draw (key "ui"): the chain's overlays (world map, camera button, ImGui) on the finished frame; prepare outside a pass, draw at the end of
// the last pass on the swapchain, full size, no depth
struct NpcHook { void* user; bool (*prepare)(void*, SDL_GPUCommandBuffer*); void (*fill)(void*, md::npcskin::Frame&);
    void (*ui_prepare)(void*, SDL_GPUCommandBuffer*); void (*ui_draw)(void*, SDL_GPUCommandBuffer*, SDL_GPURenderPass*); };
// The renderer's one-time start work (pipelines, ground arrays, ground programs), before the first frame: between its steps the loading picture can still be shown.
void Prewarm(const MdCamera& cam);
void RenderFrame(const MdCamera& cam, float aspect, const NpcHook* npcs = nullptr, float now_s = 0.f);
// comparisons in one running game (md.onepass_set / md.onepass_settings): key "nearlive" (metres), "grass", "grassvlight", "aa" (0 off, 1 CMAA 2, 2 FXAA), "expo", "sky" (0..2), "rocks", "npc" (bodies and hair), "scale" (0.5..1), "ui", "features" (map features with their own textures)
bool Set(const char* key, float value);
bool AdaptedLogLum(float& out);   // R14 arm B: log of the adapted luminance kept on the CPU; false when that arm is off
void ReportSettings();   // prints the "[onepass] settings:" line with the values in use now
}
