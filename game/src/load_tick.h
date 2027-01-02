#pragma once
// The window answers while the game loads and the loading bar shows the real progress (coordinator 8285870965, 8286858029):
// long load code calls Step() / Part() between pieces of work; the bar moves only when a piece is finished.
// Events are pumped, the close button and Esc quit at the next piece, input given during the load is dropped.
#include <SDL3/SDL.h>
#include <cstdio>
#include <cstring>
#include <monkey_dust/platform/input.h>
#include <monkey_dust/platform/window.h>
#include "render/splash_screen.h"
#include "load_hook.h"

namespace md::load {

// Weights = seconds of each piece in a warm load on the owner's class of laptop (logs of 01.01, coordinator report 8286095910).
// A name that is not here does not move the bar. "first frame" is everything between the loop start and the first picture.
struct Weight { const char* name; float s; };
inline constexpr Weight kWeights[] = {
    {"JobSystem::Init", 0.47f}, {"NavSystem::Init+StartWorker", 0.07f}, {"AnimationSoA::Init+LoadClips", 0.01f}, {"NpcRender::Init", 0.66f}, {"Light Init", 0.02f},
    {"BiomeRegistry load", 0.52f}, {"TerrainAtlas_Load", 0.64f}, {"GraniteTerrainInit", 1.05f}, {"terrain chunks", 0.27f}, {"InitKenshiOverlay", 0.63f},
    {"InitGroundBaked", 0.51f}, {"InitOverlayMask", 0.26f}, {"Init() total (props/water/sky/solid pipelines)", 2.30f}, {"first frame", 6.0f},
};
inline constexpr int kCount = int(sizeof(kWeights) / sizeof(kWeights[0]));

inline bool     g_active = false, g_quit_ok = false;
inline bool     g_present = true;   // false once the game loop renders: the frame holds the window's image, a second present there hung the main thread
inline uint64_t g_start = 0, g_last = 0, g_drawn = 0, g_worst = 0;
inline float    g_p = 0.f;
inline char     g_worst_at[64] = "", g_at[64] = "";
inline int      g_stills = 0;

inline void Advance(const char* name, float fraction) {   // the pieces before `name` are done, `fraction` of `name` is done
    float before = 0.f, total = 0.f, own = -1.f;
    for (int i = 0; i < kCount; ++i) {
        if (own < 0.f && !strcmp(kWeights[i].name, name)) own = kWeights[i].s;
        if (own < 0.f) before += kWeights[i].s;
        total += kWeights[i].s;
    }
    if (own < 0.f) return;
    const float p = (before + own * fraction) / total;
    if (p > g_p) g_p = p < 0.99f ? p : 0.99f;   // never back, never full before the first picture
}

inline void Pump(const char* at) {
    if (!g_active || !SDL_IsMainThread()) return;
    SDL_PumpEvents();
    const uint64_t now = SDL_GetTicksNS();
    if (now - g_last > g_worst) { g_worst = now - g_last; snprintf(g_worst_at, sizeof g_worst_at, "%s", at); }
    g_last = now;
    if (strcmp(at, g_at)) { snprintf(g_at, sizeof g_at, "%s", at); fprintf(stderr, "[load] step t=%.3f %s\n", now / 1e9, at); }
    const bool esc = _sdl3_input::s_next[SDL_SCANCODE_ESCAPE];
    if (g_quit_ok && (_sdl3_input::s_quit || esc)) {   // nothing is saved yet: leave without tearing down a half-built game
        fprintf(stderr, "[exit] quit during the load (%s) at \"%s\", %.2f s after SDL start\n", esc ? "Esc" : "window close / quit", at, now / 1e9);
        fflush(nullptr);
        SDL_HideWindow(_wnd::ptr());
        std::_Exit(0);
    }
    if (!g_present || now - g_drawn < 100000000ull) return;
    g_drawn = now;
    SplashScreen& sp = SplashScreen::Get();
    sp.SetProgress(g_p);
    sp.Present();
    fprintf(stderr, "[load] t=%.3f p=%.3f\n", now / 1e9, g_p);
    static const bool stills = getenv("MD_LOAD_STILLS") != nullptr;   // 4 pictures of the screen as drawn, for a look at the load
    if (stills && g_stills < 4 && now - g_start > (1ull + 3ull * g_stills) * 1000000000ull) {
        char path[64]; snprintf(path, sizeof path, "temp_/load_still_%d.png", ++g_stills);
        sp.SaveFrame(path, window_get_width(), window_get_height(), 0);
    }
}

inline void OnStep(const char* at) { Advance(at, 1.f); Pump(at); }
inline void OnPart(const char* at, int done, int total) { if (total > 0) Advance(at, float(done) / float(total)); Pump(at); }

// `quit_ok`: the interactive start; a scenario run keeps the screen but not the quit.
inline void Begin(bool quit_ok) { g_active = true; g_quit_ok = quit_ok; g_start = g_last = SDL_GetTicksNS(); g_hook = &OnStep; g_part_hook = &OnPart; }

// Keys, clicks and the wheel given during the load must do nothing later.
inline void DropInput() {
    if (!g_active) return;
    SDL_FlushEvents(SDL_EVENT_KEY_DOWN, SDL_EVENT_MOUSE_WHEEL);
    memset(_sdl3_input::s_next, 0, sizeof _sdl3_input::s_next);
    memset(_sdl3_input::s_mnext, 0, sizeof _sdl3_input::s_mnext);
    memset(_sdl3_input::s_down, 0, sizeof _sdl3_input::s_down);
    _sdl3_input::s_scroll_accum = 0.f;
}

// After the first frame of the game loop: the first picture is on its way, the bar is full, the screen goes.
inline void End() {
    if (!g_active) return;
    Pump("first picture");
    DropInput();
    g_active = false;
    g_hook = nullptr;
    g_part_hook = nullptr;
    SplashScreen::Get().Shutdown();
    fprintf(stderr, "[load] done t=%.3f p=1.000\n", SDL_GetTicksNS() / 1e9);
    fprintf(stderr, "[load] longest stretch without events: %.0f ms (ending at \"%s\")\n", g_worst / 1e6, g_worst_at);
}

}  // namespace md::load
