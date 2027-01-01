# game/src/ — CLAUDE.md

## Frame loop (`main.cpp`)
One loop per rendered frame: frame cap, `input_begin_frame()`, the event pump, camera and player input, terrain streaming, world clock, `RenderFrame`. The game has **no fixed logic tick** in this loop: only the world clock runs (`gs.game_time_hours`); the 10 TPS step exists in the scenario driver (`autonomy/scenario_driver.cpp`). With `MD_SLICE=1` the squad test (`md::slice::Update`) moves the characters.

**SDL event pump:** one `SDL_PollEvent` loop, at the start of the frame after `input_begin_frame()`. `window_end_frame()` does not drain the queue, otherwise clicks between `imgui_new_frame` and `window_end_frame` are lost.

## ECS (gaia-ecs): collect, then apply
No registry mutation during iteration: collect first, apply after. The canonical pattern is `docs/ENGINE_REFERENCE.md` §3.4.
```cpp
auto& reg = md::MdRegistry::Get();
static md::MdEntity dead[512]; int n = 0;
static auto q = reg.Raw().query().all<Combat&>();
md::MdEach(q, [&](md::MdEntity e, Combat& c) { if (c.is_dead && n < 512) dead[n++] = e; });
for (int i = 0; i < n; ++i)
    if (reg.Valid(dead[i])) {
        TransformSoA::Get().Free(dead[i]);   // before Destroy
        reg.Destroy(dead[i]);
    }
```

## Rule M-A (platform isolation)
Only `main.cpp` includes `platform/input.h` / `audio.h` / `window.h`. `#include "platform_input.h"` outside `main.cpp` / `EditorMain.cpp` is forbidden.
> The code contradicts this rule (`game_common.h`, `imgui_platform.h` and render files include the platform headers; `platform_input.h` and `EditorMain.cpp` do not exist). Removing or changing the rule is the owner's decision (listed in `docs/research/DOC_SYNC_2027-01-01.md`).

## No std::vector / malloc in the hot path
Fixed arrays `[MAX_N]`; no allocation in combat, AI and navigation ticks.
Path indexing: `X=path[i*3], Y=path[i*3+1], Z=path[i*3+2]`, not `path[i]`.

Deeper: `docs/ENGINE_REFERENCE.md`.
