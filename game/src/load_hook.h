#pragma once
// Called by long load code between its steps; the game sets it (load_tick.h), the editor does not.
namespace md::load {
inline void (*g_hook)(const char* at) = nullptr;
inline void Step(const char* at) { if (g_hook) g_hook(at); }
inline void (*g_part_hook)(const char* at, int done, int total) = nullptr;
inline void Part(const char* at, int done, int total) { if (g_part_hook) g_part_hook(at, done, total); }   // `done` of `total` pieces of `at`
}  // namespace md::load
