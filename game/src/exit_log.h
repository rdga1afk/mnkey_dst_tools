#pragma once
// Why the game loop ended, printed for every way out (coordinator 8285618481), and when the first frames were shown. Included by main.cpp only.
#include <SDL3/SDL.h>
#include <cstdio>
#include <signal.h>
#include <unistd.h>

namespace md::exitlog {

inline volatile sig_atomic_t g_sig = 0;
inline volatile pid_t g_sig_pid = 0;
inline struct sigaction g_prev[NSIG];

inline void OnSignal(int s, siginfo_t* i, void* u) {
    g_sig = s; g_sig_pid = i ? i->si_pid : 0;
    const struct sigaction& p = g_prev[s];   // SDL turns SIGINT / SIGTERM into a quit event: keep that
    if (p.sa_flags & SA_SIGINFO) p.sa_sigaction(s, i, u);
    else if (p.sa_handler == SIG_DFL) { signal(s, SIG_DFL); raise(s); }
    else if (p.sa_handler != SIG_IGN) p.sa_handler(s);
}

// Call after the window exists (SDL has installed its own handlers by then).
inline void Install() {
    for (int s : {SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGPIPE}) {
        struct sigaction a = {};
        a.sa_sigaction = OnSignal; a.sa_flags = SA_SIGINFO | SA_RESTART;
        sigemptyset(&a.sa_mask);
        sigaction(s, &a, &g_prev[s]);
    }
}

inline void Event(const SDL_Event& e) {
    const char* what = e.type == SDL_EVENT_QUIT ? "quit" : e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED ? "window close requested"
                     : e.type == SDL_EVENT_WINDOW_DESTROYED ? "window destroyed" : e.type == SDL_EVENT_TERMINATING ? "terminating"
                     : (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_ESCAPE) ? (e.key.repeat ? "Esc key (repeat)" : "Esc key") : nullptr;
    if (what) fprintf(stderr, "[exit] event: %s at %.2f s after SDL start (event time %.2f s, window %u)\n", what, SDL_GetTicks() / 1000.0, e.common.timestamp / 1e9, e.window.windowID);
    if (what && e.type == SDL_EVENT_KEY_DOWN) {   // where the key came from: a real keyboard has a device id and a platform scancode
        const char* dev = SDL_GetKeyboardNameForID(e.key.which);
        fprintf(stderr, "[exit] key: device %u (%s), raw %u, mod 0x%x\n", e.key.which, dev ? dev : "?", e.key.raw, e.key.mod);
    }
}

inline void Frame(long n) {
    if (n == 1 || n == 2 || n == 10) fprintf(stderr, "[start] frame %ld done at %.2f s after SDL start\n", n, SDL_GetTicks() / 1000.0);
}

inline void Loop(const char* reason, long frames) {
    if (g_sig) fprintf(stderr, "[exit] signal %d (%s) from pid %d\n", (int)g_sig, strsignal((int)g_sig), (int)g_sig_pid);
    fprintf(stderr, "[exit] main loop ended: %s; %ld frames, %.2f s after SDL start\n", reason, frames, SDL_GetTicks() / 1000.0);
}

}  // namespace md::exitlog
