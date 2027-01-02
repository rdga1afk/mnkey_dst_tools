#pragma once
// The window answers while the game loads and the loading bar shows the real progress (coordinator 8285870965, 8286858029):
// long load code calls Step() / Part() between pieces of work; the bar moves only when a piece is finished.
// Events are pumped, the close button and Esc quit at the next piece, input given during the load is dropped.
#include <SDL3/SDL.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <monkey_dust/platform/input.h>
#include <monkey_dust/platform/window.h>
#include "render/splash_screen.h"
#include <monkey_dust/core/load_tick.h>
#include "load_hook.h"

namespace md::load {

// The bar follows the time line of the last start: every piece of work is a named mark ("name#k" for the k-th time a name is reached)
// with the second it was reached, saved to <cache>/monkeydust/load_timeline_<renderer>.txt. The tables below (a warm start of 02.01, the long steps) are for the first start only.
struct Mark { char key[72]; float end_s; };
inline constexpr int kMaxMarks = 2048;
inline Mark g_prev[kMaxMarks]; inline int g_nprev = 0;   // the last start
inline Mark g_now[kMaxMarks];  inline int g_nnow = 0;    // this one
struct First { const char* key; float end_s; };
inline constexpr First kFirstNew[] = { {"shader programs#1", 0.11f}, {"shader programs#2", 0.40f}, {"shader programs#4", 0.41f}, {"pipelines#2", 0.73f}, {"game data merge#15", 1.03f}, {"game data merge#16", 1.58f}, {"game data merge#56", 2.54f}, {"game data file#9", 2.82f}, {"BiomeRegistry load#1", 3.44f}, {"TerrainAtlas_Load#1", 4.65f}, {"terrain.Init#1", 6.15f}, {"InitKenshiOverlay#1", 6.45f}, {"game data merge#98", 7.05f}, {"game data merge#99", 7.72f}, {"game data merge#112", 8.01f}, {"pipelines#25", 8.41f}, {"game data file#20", 10.03f}, {"game data records#137", 10.70f}, {"shader programs#44", 12.64f}, {"shader programs#45", 13.18f}, {"game data merge#224", 13.96f}, {"world#1", 14.43f} };
inline constexpr First kFirstOld[] = { {"shader programs#1", 0.09f}, {"shader programs#2", 0.38f}, {"shader programs#4", 0.40f}, {"pipelines#2", 0.80f}, {"game data records#17", 1.01f}, {"game data records#18", 1.72f}, {"game data merge#28", 2.05f}, {"game data file#5", 2.31f}, {"game data merge#56", 2.71f}, {"game data file#9", 3.04f}, {"game data merge#84", 3.50f}, {"BiomeRegistry load#1", 3.76f}, {"TerrainAtlas_Load#1", 4.76f}, {"terrain.Init#1", 6.22f}, {"InitKenshiOverlay#1", 6.52f}, {"game data records#100", 7.01f}, {"game data records#101", 7.81f}, {"game data merge#121", 10.09f}, {"game data merge#122", 10.92f}, {"game data merge#168", 12.29f}, {"shader programs#22", 12.75f}, {"world#1", 14.15f} };
inline char g_file[512] = "";

inline bool     g_active = false, g_quit_ok = false;
inline bool     g_present = true;   // false once the game loop renders: then the frame itself draws the picture (Cover), a second present there hung the main thread
inline uint64_t g_start = 0, g_last = 0, g_drawn = 0, g_worst = 0, g_logged = 0;
inline float    g_p = 0.f;
inline char     g_worst_at[64] = "", g_at[64] = "";
inline int      g_stills = 0;

inline float Seconds() { return float((SDL_GetTicksNS() - g_start) / 1e9); }

inline int FindPrev(const char* key) { for (int i = 0; i < g_nprev; ++i) if (!strcmp(g_prev[i].key, key)) return i; return -1; }

inline void Raise(float p) { if (p > g_p) g_p = p < 0.99f ? p : 0.99f; }   // never back, never full before the world is shown

// `fraction` of the piece `key` is done (1: the mark is reached).
inline void Advance(const char* key, float fraction) {
    const int i = FindPrev(key);
    if (i < 0 || g_nprev < 1) return;
    const float total = g_prev[g_nprev - 1].end_s, from = i > 0 ? g_prev[i - 1].end_s : 0.f;
    if (total > 0.f) Raise((from + (g_prev[i].end_s - from) * fraction) / total);
}

inline void Reach(const char* name) {
    if (g_nnow >= kMaxMarks) return;
    int k = 1;
    const size_t n = strlen(name);
    for (int i = 0; i < g_nnow; ++i) if (!strncmp(g_now[i].key, name, n) && g_now[i].key[n] == '#') ++k;
    snprintf(g_now[g_nnow].key, sizeof g_now[0].key, "%s#%d", name, k);
    g_now[g_nnow].end_s = Seconds();
    Advance(g_now[g_nnow].key, 1.f);
    ++g_nnow;
}

inline void LoadTimeline() {
    const char* home = getenv("HOME");
    const char* xdg = getenv("XDG_CACHE_HOME");
    const char* full = getenv("MD_ONEPASS_FULL");
    const bool one_pass = full && strcmp(full, "0") != 0;
    g_nprev = 0;
    if ((xdg && xdg[0]) || home) {
        char dir[400];
        if (xdg && xdg[0]) snprintf(dir, sizeof dir, "%s/monkeydust", xdg); else snprintf(dir, sizeof dir, "%s/.cache/monkeydust", home);
        snprintf(g_file, sizeof g_file, "%s/load_timeline_%s.txt", dir, one_pass ? "new" : "old");
        if (FILE* f = fopen(g_file, "r")) {
            while (g_nprev < kMaxMarks && fscanf(f, "%f\t%71[^\n]\n", &g_prev[g_nprev].end_s, g_prev[g_nprev].key) == 2) ++g_nprev;
            fclose(f);
        }
    }
    if (g_nprev == 0) {
        auto first = [](const auto& t) { for (const First& x : t) { snprintf(g_prev[g_nprev].key, sizeof g_prev[0].key, "%s", x.key); g_prev[g_nprev++].end_s = x.end_s; } };
        if (one_pass) first(kFirstNew); else first(kFirstOld);
    }
}

inline void SaveTimeline() {
    if (!g_file[0]) return;
    if (FILE* f = fopen(g_file, "w")) {
        for (int i = 0; i < g_nnow; ++i) fprintf(f, "%.3f\t%s\n", g_now[i].end_s, g_now[i].key);
        fclose(f);
    }
}

inline void LogBar(uint64_t now) {
    if (now - g_logged < 100000000ull) return;
    g_logged = now;
    fprintf(stderr, "[load] t=%.3f p=%.3f\n", now / 1e9, g_p);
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
    LogBar(now);
    static const bool stills = getenv("MD_LOAD_STILLS") != nullptr;   // 4 pictures of the screen as drawn, for a look at the load
    if (stills && g_stills < 4 && now - g_start > (1ull + 3ull * g_stills) * 1000000000ull) {
        char path[64]; snprintf(path, sizeof path, "temp_/load_still_%d.png", ++g_stills);
        sp.SaveFrame(path, window_get_width(), window_get_height(), 0);
    }
}

inline void OnStep(const char* at) { if (!g_active || !SDL_IsMainThread()) return; Reach(at); Pump(at); }
inline void OnAside() { if (g_active && SDL_IsMainThread()) Pump(g_at); }
inline void OnPart(const char* at, int done, int total) {
    if (!g_active || !SDL_IsMainThread()) return;
    char key[72]; snprintf(key, sizeof key, "%s#1", at);
    if (total > 0) Advance(key, float(done) / float(total));
    if (done == total) Reach(at); 
    Pump(at);
}

// The frame of the last phase: the picture over the whole window, in the frame's own command buffer (one present a frame).
inline void OnCover(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* window, unsigned w, unsigned h) {
    Pump("frame");
    SplashScreen& sp = SplashScreen::Get();
    sp.SetProgress(g_p);
    sp.Draw(cmd, window, w, h);
    LogBar(SDL_GetTicksNS());
}

// `quit_ok`: the interactive start; a scenario run keeps the screen but not the quit.
inline void Begin(bool quit_ok) {
    g_active = true; g_quit_ok = quit_ok; g_start = g_last = SDL_GetTicksNS(); g_hook = &OnStep; g_part_hook = &OnPart; g_pump_hook = &OnAside; md::g_load_tick = &OnStep;
    LoadTimeline();
}

// The game loop takes over: from here every frame draws the picture itself until the renderer says the world is ready.
inline void BeginLoop() {
    if (!g_active) return;
    Reach("game ready");
    g_present = false;
    g_world_ready = false;
    g_loading = true;
    g_cover_hook = &OnCover;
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

// The world is ready (or a minute has passed in the loop): the next frame shows it.
inline void End() {
    if (!g_active) return;
    Reach("world");
    Pump("first picture");
    SaveTimeline();
    DropInput();
    g_active = false;
    g_loading = false;
    g_pump_hook = nullptr;
    md::g_load_tick = nullptr;
    g_cover_hook = nullptr;
    g_hook = nullptr;
    g_part_hook = nullptr;
    SplashScreen::Get().Shutdown();
    fprintf(stderr, "[load] done t=%.3f p=1.000\n", SDL_GetTicksNS() / 1e9);
    fprintf(stderr, "[load] longest stretch without events: %.0f ms (ending at \"%s\")\n", g_worst / 1e6, g_worst_at);
}

}  // namespace md::load
