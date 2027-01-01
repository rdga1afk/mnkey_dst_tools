#pragma once
// Called by long load code between its steps; the game sets it (load_tick.h), the editor does not.
namespace md::load {
inline void (*g_hook)(const char* at) = nullptr;
inline void Step(const char* at) { if (g_hook) g_hook(at); }
}  // namespace md::load
