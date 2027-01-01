#pragma once
// The window answers while the game loads (coordinator 8285870965): long load code calls Tick() between its steps.
// Tick pumps the events, redraws the loading picture and quits on the close button or Esc. Input given during the load is dropped.
#include <SDL3/SDL.h>
#include <cstdio>
#include <cstring>
#include <monkey_dust/platform/input.h>
#include <monkey_dust/platform/window.h>
#include "render/splash_screen.h"
#include "load_hook.h"

namespace md::load {

inline bool     g_active = false;          // interactive start only (not --exec)
inline uint64_t g_last = 0, g_drawn = 0, g_worst = 0;
inline char     g_worst_at[64] = "";

inline void Tick(const char* at);
inline void Begin() { g_active = true; g_last = SDL_GetTicksNS(); g_hook = &Tick; }

// `at`: the step that has just been finished or is running; also the place where a quit request takes effect.
inline void Tick(const char* at) {
    if (!g_active || !SDL_IsMainThread()) return;
    SDL_PumpEvents();
    const uint64_t now = SDL_GetTicksNS();
    if (now - g_last > g_worst) { g_worst = now - g_last; snprintf(g_worst_at, sizeof g_worst_at, "%s", at); }
    g_last = now;
    const bool esc = _sdl3_input::s_next[SDL_SCANCODE_ESCAPE];
    if (_sdl3_input::s_quit || esc) {   // nothing is saved yet: leave without tearing down a half-built game
        fprintf(stderr, "[exit] quit during the load (%s) at \"%s\", %.2f s after SDL start\n", esc ? "Esc" : "window close / quit", at, now / 1e9);
        fflush(nullptr);
        SDL_HideWindow(_wnd::ptr());
        std::_Exit(0);
    }
    if (now - g_drawn > 100000000ull) { g_drawn = now; SplashScreen::Get().Present(); }   // no-op after the splash is closed
}

// Keys, clicks and the wheel given during the load must do nothing later.
inline void DropInput() {
    if (!g_active) return;
    SDL_FlushEvents(SDL_EVENT_KEY_DOWN, SDL_EVENT_MOUSE_WHEEL);
    memset(_sdl3_input::s_next, 0, sizeof _sdl3_input::s_next);
    memset(_sdl3_input::s_mnext, 0, sizeof _sdl3_input::s_mnext);
    memset(_sdl3_input::s_down, 0, sizeof _sdl3_input::s_down);
    _sdl3_input::s_scroll_accum = 0.f;
}

// After the first frame of the game loop.
inline void End() {
    if (!g_active) return;
    Tick("first frame");
    DropInput();
    g_active = false;
    fprintf(stderr, "[load] longest stretch without events: %.0f ms (ending at \"%s\")\n", g_worst / 1e6, g_worst_at);
}

}  // namespace md::load
