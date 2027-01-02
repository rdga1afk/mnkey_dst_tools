#pragma once
#include <atomic>
#include <chrono>
#include <thread>
// Called by long load code and by the renderers; the game sets the hooks (load_tick.h), the editor does not.
struct SDL_GPUCommandBuffer;
struct SDL_GPUTexture;
namespace md::load {
inline void (*g_pump_hook)() = nullptr;
// A piece of pure CPU work (no GPU, no window) on its own thread, so that the window keeps answering while it runs.
template <class F> void Aside(F&& f) {
    if (!g_pump_hook) { f(); return; }
    std::atomic<bool> done{ false };
    std::thread t([&] { f(); done.store(true); });
    while (!done.load()) { g_pump_hook(); std::this_thread::sleep_for(std::chrono::milliseconds(20)); }
    t.join();
}
inline void (*g_hook)(const char* at) = nullptr;
inline void Step(const char* at) { if (g_hook) g_hook(at); }
inline void (*g_part_hook)(const char* at, int done, int total) = nullptr;
inline void Part(const char* at, int done, int total) { if (g_part_hook) g_part_hook(at, done, total); }   // `done` of `total` pieces of `at`
// The last phase runs inside the game loop: the picture is the frame's only window output, drawn over the world in the frame's own command buffer.
inline bool g_loading = false;       // set while the picture covers the world: a renderer may do more of its start work per frame
inline bool g_world_ready = false;   // set by the renderer: pipelines made and every ground tile in view baked
inline void (*g_cover_hook)(SDL_GPUCommandBuffer*, SDL_GPUTexture*, unsigned w, unsigned h) = nullptr;
inline void Cover(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* window, unsigned w, unsigned h) { if (g_cover_hook && g_loading) g_cover_hook(cmd, window, w, h); }
}  // namespace md::load
