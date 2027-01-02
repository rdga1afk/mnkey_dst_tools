#pragma once
// Where «go there» sends each of the selected (AI slice 1; contract and addresses in the private docs): the first goes to the point, every other to a random
// point of a disc around it. Behaviour fixed by the original's own function (private tools_private/research/disc_emu.py); test_order_spots.cpp holds its numbers.
// Points are in the original's units. The random numbers are the original's generator (MSVC rand), seeded with the number of the selected at every such order.
#include <cmath>
#include <cstdint>

#ifndef MD_PORTED_LOGIC
#error "ported game logic: list the including file in md_ported_logic() (tools/cmake/ported_logic.cmake)"
#endif

namespace md::ai {

inline void OrderSpots(const float target[3], int n, float (*out)[3]) {
    uint32_t state = static_cast<uint32_t>(n);
    auto next = [&] {
        state = state * 214013u + 2531011u;
        return static_cast<float>(static_cast<double>((state >> 16) & 0x7fffu) * (1.0 / 32768.0));
    };
    const float wide = std::sqrt(static_cast<float>(n) * 60.f);
    for (int i = 0; i < n; ++i) {
        out[i][0] = target[0]; out[i][1] = target[1]; out[i][2] = target[2];
        if (i == 0) continue;
        const float r = next() * wide + 5.f;
        const float a = next() * 6.28318530717958647692f;
        out[i][0] += std::sin(a) * r;
        out[i][2] += std::cos(a) * r;
    }
}

}  // namespace md::ai
