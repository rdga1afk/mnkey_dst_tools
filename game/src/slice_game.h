#pragma once
// Q04 vertical slice in the running game (#212), behind MD_SLICE=1 (off by default: nothing here runs and the click-to-move of the player stays as before).
// The squad is the player entity plus the other members of the record "The Cannibal Hunters" (TEST-ONLY start, see slice_game.cpp); selection, move orders, steering and avoidance come from engine/include/monkey_dust/world/slice_squad.h;
// the path comes from the install navmesh (md::nav::NavWorld). Left click selects (shift adds), right click (quick, no orbit) orders a move (shift = walk, else jog),
// the camera follows the selection centre.
#include <monkey_dust/ecs/md_registry.h>
#include <monkey_dust/render/md_camera.h>
#include <cstdint>

namespace md::slice {

struct Input {
    float mouse_x = 0.f, mouse_y = 0.f;
    int screen_w = 0, screen_h = 0;
    bool lmb_click = false, rmb_click = false, shift = false;   // one frame each (a click is a release after a short press)
};

void TownNpcNow(MdEntity player);                   // md.town_npc_spawn: the same spawn at once, only with MD_TOWN_NPC=1
void TownNpcTick(MdEntity player);                  // MD_TOWN_NPC=1 (DE-364): once, when the player is near the Hub
bool Enabled();                                    // getenv("MD_SLICE") == "1"
void Update(MdEntity player, MdCamera& camera, const Input& in, float dt, float& cam_x, float& cam_z);   // spawns the squad on the first call; sets the camera centre
void OrderWorld(float ax, float az, bool walk, bool queue);   // md.slice_order: the same order as a right click, the goal in world metres; after the first Update. queue: with MD_AI=1 only
void SelectAll();                                  // md.slice_select_all: every squad member takes the next orders
int Observe(int who, char* out, int size);          // md.observe: the AI chain's state of squad member `who` (0-based) as text, MD_AI=1; returns the length, 0 = nothing
bool AiHash(uint64_t& h);                           // state_hash group «ai»: folds the chains' state into h; false when there is no chain
int WorldPositions(float* xyz, int max_chars);      // md.slice_positions: x, y, z of the squad in world metres; returns how many

}  // namespace md::slice
