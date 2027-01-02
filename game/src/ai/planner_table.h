#pragma once
// The order types a move order can lead the planner to, as the original registers them (generated from the private record dump; AI slice 1, row A3).
// Numbers only: condition keys, what each type makes true, what it needs, and which types make a condition true, in the original order.
#include <cstdint>

namespace md::ai {

struct Cond { uint16_t key; uint8_t wanted; };
struct OrderType {
    int id; int n_effects; Cond effects[4]; int n_conds; Cond conds[6]; Cond extra;   // extra.key 0 = none
    bool finder; bool restricted; bool needs_target; bool goal;
};
struct Makers { Cond cond; int n; int ids[7]; };

inline constexpr OrderType kOrderTypes[] = {
    { 0x1, 4, {{0x1,1},{0x45,0},{0x28,1},{0x29,1}}, 6, {{0x1b,1},{0x18,0},{0x53,0},{0x3c,1},{0x5a,1},{0x3b,1}}, {0,0}, false, false, true, true },
    { 0x6, 1, {{0x5,1}}, 2, {{0x8b,0},{0x26,1}}, {0,0}, false, false, false, true },
    { 0x7, 3, {{0x5,0},{0x9d,0},{0x9c,0}}, 0, {}, {0,0}, false, false, false, true },
    { 0x1c, 3, {{0x18,0},{0x19,0},{0x1a,0}}, 1, {{0x53,0}}, {0,0}, false, false, false, true },
    { 0x1d, 1, {{0x1,1}}, 5, {{0x18,0},{0x53,0},{0x3c,1},{0x5a,1},{0x3b,1}}, {0,0}, false, false, true, true },
    { 0x43, 3, {{0x2e,1},{0x28,1},{0x29,1}}, 6, {{0x1b,1},{0x18,0},{0x53,0},{0x3c,1},{0x5a,1},{0x3b,1}}, {0,0}, false, false, true, true },
    { 0x48, 1, {{0x34,1}}, 2, {{0x36,0},{0x39,1}}, {0,0}, false, false, true, true },
    { 0x49, 1, {{0x34,0}}, 2, {{0x38,0},{0x39,1}}, {0,0}, false, false, true, true },
    { 0x4a, 1, {{0x35,1}}, 2, {{0x37,0},{0x3a,1}}, {0,0}, false, false, false, true },
    { 0x4c, 1, {{0x36,0}}, 4, {{0x26,1},{0xa6,1},{0x1,1},{0x9d,0}}, {0,0}, false, true, true, true },
    { 0x4e, 1, {{0x36,0}}, 2, {{0x46,1},{0x39,1}}, {0,0}, false, false, true, true },
    { 0x50, 1, {{0x37,0}}, 2, {{0x46,1},{0x3a,1}}, {0,0}, false, false, true, true },
    { 0x51, 3, {{0x36,0},{0x38,1},{0x34,1}}, 4, {{0x46,0},{0x80,0},{0x5,1},{0x39,1}}, {0,0}, false, false, true, true },
    { 0x52, 1, {{0x39,1}}, 5, {{0x1b,1},{0x18,0},{0x53,0},{0x5a,1},{0x3c,1}}, {0,0}, false, false, true, true },
    { 0x53, 1, {{0x3a,1}}, 3, {{0x1b,1},{0x18,0},{0x53,0}}, {0,0}, false, false, false, true },
    { 0x54, 1, {{0x3c,1}}, 0, {}, {0x35,1}, true, false, false, false },
    { 0x55, 1, {{0x3b,1}}, 0, {}, {0x34,1}, true, false, false, false },
    { 0x5f, 2, {{0x38,0},{0x47,0}}, 3, {{0x26,1},{0x1,1},{0x1a,0}}, {0,0}, false, false, true, true },
    { 0x68, 0, {}, 1, {{0x14,1}}, {0,0}, false, false, false, false },
    { 0x74, 1, {{0x53,0}}, 1, {{0x2d,1}}, {0,0}, false, false, false, true },
    { 0x79, 1, {{0x5b,1}}, 3, {{0x1b,1},{0x1a,0},{0x3c,1}}, {0,0}, false, false, true, true },
    { 0x7a, 1, {{0x5a,1}}, 1, {{0x36,0}}, {0x34,1}, true, true, false, false },
    { 0x7b, 2, {{0x36,0},{0x38,1}}, 6, {{0x46,0},{0x9e,0},{0xa5,1},{0x5,1},{0x5b,1},{0x34,0}}, {0,0}, false, false, true, true },
    { 0x8c, 1, {{0x36,0}}, 2, {{0x46,1},{0x39,1}}, {0,0}, false, true, true, true },
    { 0xd0, 1, {{0x53,0}}, 1, {{0x2d,1}}, {0,0}, false, false, false, true },
    { 0x101, 1, {{0x53,0}}, 1, {{0x2d,1}}, {0,0}, false, false, false, true },
    { 0x10e, 1, {{0x5a,1}}, 0, {}, {0xa3,1}, true, true, false, false },
    { 0x110, 1, {{0xa3,1}}, 5, {{0x46,0},{0xa5,1},{0x9e,0},{0x5,1},{0x2e,1}}, {0,0}, false, false, true, true },
    { 0x11d, 1, {{0x36,0}}, 4, {{0x26,1},{0x7a,1},{0x1,1},{0x9d,0}}, {0,0}, false, true, true, true },
    { 0x11f, 3, {{0x37,0},{0x38,1},{0x34,1}}, 4, {{0x46,0},{0x80,0},{0x5,1},{0x39,1}}, {0,0}, false, false, true, true },
    { 0x122, 2, {{0x36,0},{0x38,1}}, 6, {{0x46,0},{0x9e,0},{0xa5,1},{0x5,1},{0x5b,1},{0x34,0}}, {0,0}, false, false, true, true },
};

inline constexpr Makers kMakers[] = {
    { {0x18,0}, 1, {0x1c} },
    { {0x53,0}, 3, {0x74,0xd0,0x101} },
    { {0x3c,1}, 1, {0x54} },
    { {0x5a,1}, 2, {0x7a,0x10e} },
    { {0x3b,1}, 1, {0x55} },
    { {0x36,0}, 7, {0x4c,0x4e,0x51,0x7b,0x8c,0x11d,0x122} },
    { {0x39,1}, 1, {0x52} },
    { {0x38,0}, 1, {0x5f} },
    { {0x37,0}, 2, {0x50,0x11f} },
    { {0x3a,1}, 1, {0x53} },
    { {0x1,1}, 1, {0x1} },
    { {0x9d,0}, 1, {0x7} },
    { {0x5,1}, 1, {0x6} },
    { {0x35,1}, 1, {0x4a} },
    { {0x34,1}, 3, {0x48,0x51,0x11f} },
    { {0x1a,0}, 1, {0x1c} },
    { {0x5b,1}, 1, {0x79} },
    { {0x34,0}, 1, {0x49} },
    { {0xa3,1}, 1, {0x110} },
    { {0x2e,1}, 1, {0x43} },
};

}  // namespace md::ai
