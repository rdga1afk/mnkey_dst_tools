#include "slice_game.h"
#include "ai/order_spots.h"
#include "ai/squad_ai.h"
#include "game_common.h"
#include <monkey_dust/nav/nav_world.h>
#include <monkey_dust/io/kenshi_dir.h>
#include <monkey_dust/platform/md_log.h>
#include <monkey_dust/world/slice_squad.h>
#include <monkey_dust/world/start_squad.h>
#include <monkey_dust/world/town_nodes.h>
#include <monkey_dust/world/town_spawn.h>
#include <monkey_dust/world/npc_look.h>
#include <monkey_dust/world/terrain_query.h>
#include <monkey_dust/world/chunk_def.h>
#include <monkey_dust/world/transform_soa.h>
#include <monkey_dust/world/world_transform.h>
#include <monkey_dust/components/animator.h>
#include <monkey_dust/components/nav_agent.h>
#include "render/scene_render.h"
#include "render/npc_skin_live.h"
#include <attachments.h>
#include <monkey_dust/io/ogre_mesh.h>
#include <cmath>
#include <cstdlib>
#include <cstring>

extern void md_npc_set_hair(int slot, int hair, int beard);   // render/npc_render_frame_prep.cpp: per-slot hair / beard group
extern void md_npc_set_group(int slot, int group);   // render/npc_render_frame_prep.cpp: per-slot head group
extern void md_npc_set_female(int slot, int female);   // render/npc_render_frame_prep.cpp: per-slot body (female / male)

namespace md::slice {
namespace {
constexpr float kPickRadius = 1.2f;        // m around a character's centre, 1 m above the feet

md::world::SliceSquad s_squad;
MdEntity s_ent[md::world::kSliceMaxChars];
bool s_init = false;
bool AiOn() { static const bool on = [] { const char* e = std::getenv("MD_AI"); return e && e[0] == '1'; }(); return on; }   // MD_AI=1: orders go through the ported chain (ai/squad_ai.h)
md::ai::SquadAi s_ai;

// local (WorldTransform) <-> absolute metres, the relation md.spawn_npc / md.teleport_player use
void ToAbs(float lx, float lz, float& ax, float& az) { auto& sr = SceneRender::Get(); ax = lx - sr.tnoff_x + (float)sr.zone_ox * CHUNK_SIZE; az = lz - sr.tnoff_z + (float)sr.zone_oz * CHUNK_SIZE; }
void ToLocal(float ax, float az, float& lx, float& lz) { auto& sr = SceneRender::Get(); lx = ax + sr.tnoff_x - (float)sr.zone_ox * CHUNK_SIZE; lz = az + sr.tnoff_z - (float)sr.zone_oz * CHUNK_SIZE; }

float Ground(float x, float z, float fallback) { float h; return TerrainQuery::Get().GetHeight(x, z, h) ? h : fallback; }

void Put(int i) {
    auto& reg = MdRegistry::Get();
    auto& tr = reg.Handle(s_ent[i]).get_mut<WorldTransform>();
    const md::world::SliceChar& c = s_squad.c[i];
    tr.x = c.pos[0]; tr.z = c.pos[2]; tr.y = c.pos[1];
    if (tr.slot != TransformSoA::INVALID_SLOT) {
        auto& soa = TransformSoA::Get();
        soa.px[tr.slot] = tr.x; soa.pz[tr.slot] = tr.z; soa.py[tr.slot] = tr.y; soa.MarkTransformDirty(tr.slot);
    }
}

// TEST-ONLY start (owner 18.11, DE-350): the squad is the record "The Cannibal Hunters" of the MERGED load order (base plus the core mods, as the game reads it), placed at the player's position
// (the Hub from MD_START_WORLD) with the exe's +-50 m offsets, not at the record's own start; the original start of this record is (-43500, -6625) m. The offsets come from a fixed-seed generator
// (the exe's random source differs). A record that cannot be read, or lists no member, spawns nobody besides the player and logs why: there is no silent fallback to another squad.
int SquadCount() {
    md::fcs::Install inst(md::KenshiDir()); md::fcs::LoadOrder order; md::fcs::Error err; md::fcs::GameDataContainer data;
    if (!inst.LoadOrderFor(order, err) || !data.Load(order, err)) { MD_LOG(MD_LOG_WARNING, "[slice] load order not readable (%s): the squad is only the player", err.Message().c_str()); return 1; }
    const auto m = md::world::StartSquadMembers(data, "The Cannibal Hunters");
    if (m.empty()) { MD_LOG(MD_LOG_WARNING, "[slice] merged record The Cannibal Hunters lists no squad member: the squad is only the player"); return 1; }
    return (int)m.size() < md::world::kSliceMaxChars ? (int)m.size() : md::world::kSliceMaxChars;
}

float Offset() {   // uniform in -kStartJitterMetres..+kStartJitterMetres, fixed seed
    static uint32_t st = 0x2918u;
    st = st * 1664525u + 1013904223u;
    return ((float)(st >> 8) / (float)(1u << 24) * 2.f - 1.f) * md::world::kStartJitterMetres;
}

// one NPC entity at (x, z) in WorldTransform coordinates, on the ground (fallback y_fallback); the null entity when no transform slot is free. Shared by the slice squad and the MD_TOWN_NPC residents.
MdEntity MakeNpc(float x, float z, float y_fallback, float& y_out, const float* y_at = nullptr) {
    auto& reg = MdRegistry::Get();
    auto e = reg.Create();
    reg.Handle(e).emplace<WorldTransform>();
    auto& tr = reg.Handle(e).get_mut<WorldTransform>();
    const float y = y_at ? *y_at : Ground(x, z, y_fallback);   // a spawn node brings its own height (floor of its building)
    tr.x = x; tr.z = z; tr.y = y; tr.rot_y = 0.f;
    tr.slot = TransformSoA::Get().Alloc(e, x, z, 0);
    if (tr.slot == TransformSoA::INVALID_SLOT) return MdEntity{};
    TransformSoA::Get().py[tr.slot] = y; TransformSoA::Get().MarkTransformDirty(tr.slot);
    reg.Handle(e).emplace<NavAgent>();
    reg.Handle(e).emplace<AnimatorComponent>();
    y_out = y;
    return e;
}

// MD_TOWN_NPC=1 (off by default, DE-364): the Hub's residents of the merged load order (list: town_spawn.h, 4 templates of rebirth.mod) are placed on the squad spawn nodes of the Hub's buildings
// (town_nodes.h: the buildings the town holds by its type radius, DE-364) and created as NPC entities, capped by kTownNpcBudget. Fixed seed; the Hub comes from the townlist.
void TownNpcSpawn(float fallback_y) {
    static const bool on = getenv("MD_TOWN_NPC") && getenv("MD_TOWN_NPC")[0] == '1'; if (!on) return;
    md::fcs::Install inst(md::KenshiDir()); md::fcs::LoadOrder order; md::fcs::Error err; md::fcs::GameDataContainer data;
    if (!inst.LoadOrderFor(order, err) || !data.Load(order, err)) { MD_LOG(MD_LOG_WARNING, "[town-npc] load order not readable (%s)", err.Message().c_str()); return; }
    std::vector<md::world::TownSite> towns; std::vector<md::world::TownNode> nodes; std::string e2; int hub = -1;
    if (md::world::LoadTownSites(md::KenshiDir(), data, towns, e2)) for (size_t i = 0; i < towns.size(); ++i) if (towns[i].id == "18919-Newwworld.mod") hub = (int)i;
    if (hub < 0 || !md::world::LoadTownNodes(md::KenshiDir(), data, towns, hub, nodes, e2)) { MD_LOG(MD_LOG_WARNING, "[town-npc] nodes not readable (%s)", e2.c_str()); return; }
    const auto l = md::world::MakeTownSpawnList(data, "18919-Newwworld.mod", 1);
    const std::vector<int> homes = md::world::AssignTemplateHomes(data, l, nodes);
    md::world::NodePlacer placer(nodes, 1); placer.list = &l; placer.homes = &homes;
    const auto planned = md::world::PlanTownSpawn(l, md::world::kTownNpcBudget, placer);
    size_t made = 0;
    md::KenshiResources res; res.Index(md::KenshiDir());
    size_t females = 0, undrawn = 0, pi = 0, headless = 0;
    auto endsWith = [](const std::string& s, const char* suf) { const size_t n = strlen(suf); return s.size() >= n && s.compare(s.size() - n, n, suf) == 0; };
    for (const auto& m : planned) {
        const size_t idx = pi++;
        const auto* t = data.Get(m.entry->template_id); std::string fac = l.owner;   // faction: the template's first `faction` ref, else the town owner
        if (t) if (const auto* f = t->Refs("faction")) if (!f->empty()) fac = (*f)[0].first;
        const auto look = md::world::ResolveNpcLook(data, m.entry->character, m.entry->template_id, fac, 7u + (uint32_t)idx);
        // human-skeleton races draw with the male / female human body; a race with its own skeleton is not drawn yet (no stand-in: no entity)
        if (!look.resolved || !(endsWith(look.mesh, "human_male.mesh") || endsWith(look.mesh, "human_female.mesh"))) { ++undrawn; continue; }
        float lx, lz, y; ToLocal(m.x, m.z, lx, lz);
        const MdEntity ne = MakeNpc(lx, lz, fallback_y, y, m.has_y ? &m.y : nullptr);
        if (ne == MdEntity{}) continue;
        ++made; females += look.female ? 1 : 0;
        const int slot = (int)MdRegistry::Get().Handle(ne).get_mut<WorldTransform>().slot;
        md_npc_set_female(slot, look.female ? 1 : 0);
        const auto hf = md::world::ResolveHeadFiles(data, res, look.head);   // the head textures; no files → the body set's default head
        const int grp = hf.ok() ? md::npcskin::RegisterHead(look.female, hf.diffuse, hf.normal, hf.mask) : -1;
        if (grp < 0) ++headless;
        md_npc_set_group(slot, grp < 0 ? 0 : grp);
        int hair_g = -1, beard_g = -1;   // hair / beard attachments on the body skeleton (install `Hair` material); a record without mesh or texture draws nothing
        for (int k = 0; k < 2; ++k) {
            const std::string& aid = k == 0 ? look.hair : look.beard; if (aid.empty()) continue;
            md::character::AttachmentInfo ai; if (!md::character::LoadAttachment(data, aid, ai) || !ai.HasMesh(look.female)) continue;
            md::ogre::Mesh bm; md::ogre::Error be; if (!md::ogre::ReadMesh(res.Path(look.mesh), bm, be) || !bm.has_skeleton) continue;
            md::npcskin::HairSpec hs; hs.mesh = res.Path(ai.Mesh(look.female)); hs.skeleton = res.Path(bm.skeleton); hs.texture = res.Path(ai.Texture(look.female));
            if (hs.mesh.empty() || hs.skeleton.empty() || hs.texture.empty()) continue;
            hs.color[0] = (float)((look.hair_argb >> 16) & 255u) / 255.f; hs.color[1] = (float)((look.hair_argb >> 8) & 255u) / 255.f; hs.color[2] = (float)(look.hair_argb & 255u) / 255.f;
            hs.diffuse[ai.diffuse_channel & 3] = 1.f; hs.alpha[ai.alpha_channel & 3] = 1.f; hs.threshold = (float)ai.alpha_rejection / 255.f; hs.specular = ai.specular;
            (k == 0 ? hair_g : beard_g) = md::npcskin::RegisterHair(hs);
        }
        md_npc_set_hair(slot, hair_g, beard_g);
        if (made <= 5) MD_LOG(MD_LOG_INFO, "[town-npc] member %zu at (%.1f, %.1f) m, ground y %.1f, %s", made, m.x, m.z, y, look.female ? "female" : "male");
    }
    MD_LOG(MD_LOG_INFO, "[town-npc] the Hub: owner %s, %zu templates, %zu anonymous + %zu named listed, %zu nodes, %zu planned, %zu created (%zu female), %zu race not drawn yet, %zu without own head", l.owner.c_str(), l.templates.size(), l.anonymous.size(), l.named.size(), nodes.size(), planned.size(), made, females, undrawn, headless);
}

void Spawn(MdEntity player) {
    auto& reg = MdRegistry::Get();
    const WorldTransform pt = reg.Handle(player).get_mut<WorldTransform>();
    const int count = SquadCount();
    s_ent[0] = player; s_squad.Add(pt.x, pt.y, pt.z);
    for (int i = 1; i < count; ++i) {
        const float x = pt.x + Offset(), z = pt.z + Offset();
        float y; const MdEntity e = MakeNpc(x, z, pt.y, y);
        if (e == MdEntity{}) { MD_LOG(MD_LOG_WARNING, "[slice] no free transform slot"); break; }
        s_ent[s_squad.Add(x, y, z)] = e;
    }
}

// ray through the pixel (the construction UpdateOrbitCamera uses for click-to-move)
void PixelRay(const MdCamera& camera, const Input& in, float o[3], float d[3]) {
    static constexpr float DEG2R = 0.01745329251f;
    const float asp = (float)in.screen_w / (float)in.screen_h;
    Mat4 view = camera.ViewMatrix(); const float* vf = mat4_ptr(view);
    const float thf = tanf(camera.fovy * 0.5f * DEG2R);
    const float ndx = (2.f * in.mouse_x / (float)in.screen_w) - 1.f, ndy = 1.f - (2.f * in.mouse_y / (float)in.screen_h);
    d[0] = vf[0] * (ndx * thf * asp) + vf[1] * (ndy * thf) - vf[2];
    d[1] = vf[4] * (ndx * thf * asp) + vf[5] * (ndy * thf) - vf[6];
    d[2] = vf[8] * (ndx * thf * asp) + vf[9] * (ndy * thf) - vf[10];
    const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    for (int k = 0; k < 3; ++k) d[k] /= len;
    o[0] = camera.pos.x; o[1] = camera.pos.y; o[2] = camera.pos.z;
}

int PickChar(const float o[3], const float d[3]) {
    int best = -1; float best_t = 1e9f;
    for (int i = 0; i < s_squad.n; ++i) {
        const float cx = s_squad.c[i].pos[0] - o[0], cy = s_squad.c[i].pos[1] + 1.f - o[1], cz = s_squad.c[i].pos[2] - o[2];
        const float t = cx * d[0] + cy * d[1] + cz * d[2];
        if (t < 0.f) continue;
        const float px = cx - t * d[0], py = cy - t * d[1], pz = cz - t * d[2];
        if (px * px + py * py + pz * pz <= kPickRadius * kPickRadius && t < best_t) { best_t = t; best = i; }
    }
    return best;
}

// ground point under the cursor: the ray against the horizontal plane through the camera target (as the existing click-to-move does)
bool GroundPoint(const MdCamera& camera, const float o[3], const float d[3], float& x, float& z) {
    if (d[1] > -1e-6f) return false;
    const float t = (camera.target.y - o[1]) / d[1];
    x = o[0] + t * d[0]; z = o[2] + t * d[2];
    return true;
}

// path search steps the chain may take in one tick: a number, never a time, so that a replay is the same on every machine. DEVIATION: the original searches on a
// thread of its own. A way of 1.3 km takes about 22000 steps.
constexpr int kPathStepsPerTick = 1024;
// the chain's path: the install navmesh, points in the squad's metres, searched in parts (busy while it is not done). A goal outside the loaded tiles (no polygon) is walked towards in steps: the tiles follow the camera.
int AiPath(void*, const float* from, const float* to, float (*out)[3], int max, bool& busy, md::ai::PathEnd& end) {
    float ax, az, bx, bz; ToAbs(from[0], from[2], ax, az); ToAbs(to[0], to[2], bx, bz);
    float pts[md::world::kSliceMaxWaypoints * 3]; int n = 0; bool complete = false;
    if (max > md::world::kSliceMaxWaypoints) max = md::world::kSliceMaxWaypoints;
    auto& nav = md::nav::NavWorld::Get();
    end = md::ai::PathEnd::kGoal;
    if (!nav.FindPathSliced(ax, az, bx, bz, pts, max, &n, &complete, &busy)) {
        const float dx = bx - ax, dz = bz - az, dist = std::sqrt(dx * dx + dz * dz);
        bool found = false;
        for (const float step : {400.f, 200.f, 100.f, 50.f}) {
            if (busy || step >= dist) continue;
            if ((found = nav.FindPathSliced(ax, az, ax + dx / dist * step, az + dz / dist * step, pts, max, &n, &complete, &busy))) break;
        }
        if (!found) return 0;
        end = md::ai::PathEnd::kShort;
    } else if (n == max && std::hypot(pts[(n - 1) * 3] - bx, pts[(n - 1) * 3 + 2] - bz) > 1.f) end = md::ai::PathEnd::kCut;
    else if (!complete) end = md::ai::PathEnd::kShort;
    for (int k = 0; k < n; ++k) { ToLocal(pts[k * 3], pts[k * 3 + 2], out[k][0], out[k][2]); out[k][1] = pts[k * 3 + 1]; }
    return n;
}
// where absolute metres are from the squad's metres, this frame
void AiOrigin() { ToAbs(0.f, 0.f, s_ai.origin_x, s_ai.origin_z); }

void OrderMoveTo(float lx, float lz, bool walk, bool queue = false) {
    if (AiOn()) {
        AiOrigin();
        int who[md::world::kSliceMaxChars], n = 0;
        for (int i = 0; i < s_squad.n; ++i) if (s_squad.sel.Has(i + 1)) who[n++] = i;
        if (n == 0) return;
        // each of the selected gets its own spot around the point (ai/order_spots.h). DEVIATION: «the first», who gets the point itself, is the lowest number here
        float at[3]; ToAbs(lx, lz, at[0], at[2]); at[1] = Ground(lx, lz, s_squad.c[who[0]].pos[1]);
        const float units[3] = { at[0] * md::ai::kUnitsPerMetre, at[1] * md::ai::kUnitsPerMetre, at[2] * md::ai::kUnitsPerMetre };
        float spots[md::world::kSliceMaxChars][3];
        md::ai::OrderSpots(units, n, spots);
        for (int k = 0; k < n; ++k) {
            float p[3] = { spots[k][0] / md::ai::kUnitsPerMetre, at[1], spots[k][2] / md::ai::kUnitsPerMetre };
            float sx, sz; ToLocal(p[0], p[2], sx, sz); p[1] = Ground(sx, sz, at[1]);
            s_ai.OrderMove(who[k], p, walk, queue);
        }
        return;
    }
    const md::world::SliceChar* lead = nullptr;
    for (int i = 0; i < s_squad.n; ++i) if (s_squad.sel.Has(i + 1)) { lead = &s_squad.c[i]; break; }
    if (!lead) return;
    float ax, az, bx, bz;
    ToAbs(lead->pos[0], lead->pos[2], ax, az); ToAbs(lx, lz, bx, bz);
    float pts[256 * 3]; int n = 0; bool complete = false, busy = false;
    float local[256][3];
    if (md::nav::NavWorld::Get().FindPath(ax, az, bx, bz, pts, 256, &n, &complete, &busy) && n > 0) {
        for (int k = 0; k < n; ++k) { ToLocal(pts[k * 3], pts[k * 3 + 2], local[k][0], local[k][2]); local[k][1] = pts[k * 3 + 1]; }
    } else {                                           // no navmesh polygon (or a tile still being added): a straight line, the steering still avoids neighbours
        n = 1; local[0][0] = lx; local[0][1] = lead->pos[1]; local[0][2] = lz;
    }
    s_squad.OrderMove(local, n, walk ? 0 : 1);
}
}  // namespace

bool Enabled() { static const bool on = [] { const char* e = std::getenv("MD_SLICE"); return e && e[0] == '1'; }(); return on; }

// MD_TOWN_NPC=1, independent of MD_SLICE: the Hub residents are made once, on the first frame the player is within 400 m of the Hub centre (so the ground height is there to put them on).
void TownNpcTick(MdEntity player) {
    static const bool on = getenv("MD_TOWN_NPC") && getenv("MD_TOWN_NPC")[0] == '1'; static bool done = false;
    if (!on || done) return;
    const WorldTransform pt = MdRegistry::Get().Handle(player).get_mut<WorldTransform>();
    float ax, az; ToAbs(pt.x, pt.z, ax, az);
    const float dx = ax - 9647.7f, dz = az - 15038.8f; if (dx * dx + dz * dz > 400.f * 400.f) return;
    done = true; TownNpcSpawn(pt.y);
}

void TownNpcNow(MdEntity player) { const WorldTransform pt = MdRegistry::Get().Handle(player).get_mut<WorldTransform>(); TownNpcSpawn(pt.y); }   // md.town_npc_spawn (scenarios: RunScenarioMode does not run the game loop body)

void OrderWorld(float ax, float az, bool walk, bool queue) {
    float lx, lz; ToLocal(ax, az, lx, lz);
    OrderMoveTo(lx, lz, walk, queue);
}

void SelectAll() { for (int i = 0; i < s_squad.n; ++i) if (!s_squad.sel.Has(i + 1)) s_squad.Click(i, true); }

int Observe(int who, char* out, int size) {
    if (size > 0) out[0] = 0;
    if (!AiOn() || !s_init) return 0;
    AiOrigin();
    return s_ai.Describe(s_squad, who, out, size);
}

bool AiHash(uint64_t& h) {
    if (!AiOn() || !s_ai.Any()) return false;
    h = s_ai.Hash(h);
    return true;
}

int WorldPositions(float* xyz, int max_chars) {
    int n = 0;
    for (; n < s_squad.n && n < max_chars; ++n) { ToAbs(s_squad.c[n].pos[0], s_squad.c[n].pos[2], xyz[n * 3], xyz[n * 3 + 2]); xyz[n * 3 + 1] = s_squad.c[n].pos[1]; }
    return n;
}

void Update(MdEntity player, MdCamera& camera, const Input& in, float dt, float& cam_x, float& cam_z) {
    if (!s_init) { Spawn(player); s_init = true; s_squad.Click(0, false); }
    if (AiOn() && !md::nav::NavWorld::Get().Enabled()) md::nav::NavWorld::Get().SetEnabled(true, md::KenshiDir());   // the chain's walk needs the navmesh
    if (in.screen_w > 0 && in.screen_h > 0 && (in.lmb_click || in.rmb_click)) {
        float o[3], d[3]; PixelRay(camera, in, o, d);
        if (in.lmb_click) { const int i = PickChar(o, d); if (i >= 0) s_squad.Click(i, in.shift); }
        else { float gx, gz; if (GroundPoint(camera, o, d, gx, gz)) OrderMoveTo(gx, gz, in.shift); }
    }
    if (AiOn()) { AiOrigin(); md::nav::NavWorld::Get().NewPathTick(kPathStepsPerTick); md::ai::PathFn path; path.find = AiPath; s_ai.Tick(s_squad, path); }
    md::world::SliceTick(s_squad, dt);
    for (int i = 0; i < s_squad.n; ++i) s_squad.c[i].pos[1] = Ground(s_squad.c[i].pos[0], s_squad.c[i].pos[2], s_squad.c[i].pos[1]);
    if (AiOn()) s_ai.AfterStep(s_squad, dt);   // after the ground snap: the walk reads where the body really is
    auto& reg = MdRegistry::Get();
    float sx = 0.f, sz = 0.f; int cnt = 0;
    for (int i = 0; i < s_squad.n; ++i) {
        md::world::SliceChar& c = s_squad.c[i];
        Put(i);
        const float vx = c.vel[0], vz = c.vel[2];
        auto& nav = reg.Handle(s_ent[i]).get_mut<NavAgent>();
        nav.is_moving = c.moving; nav.move_speed = c.moving ? (c.cap > md::world::kWalkCapDefault ? 2.f : 1.f) : 0.f;
        nav.desired_vel_x = vx; nav.desired_vel_z = vz;
        if (c.moving && (vx != 0.f || vz != 0.f)) reg.Handle(s_ent[i]).get_mut<WorldTransform>().rot_y = std::atan2(vx, vz);
        if (AiOn() && s_ai.Used(i)) {   // the chain's characters animate and face by what the walk says
            const md::ai::Walk& w = s_ai.Walking(i);
            nav.is_moving = w.moving; if (!w.moving) nav.move_speed = 0.f;
            if (w.moving && (w.facing.x != 0.f || w.facing.z != 0.f)) reg.Handle(s_ent[i]).get_mut<WorldTransform>().rot_y = std::atan2(w.facing.x, w.facing.z);
        }
        if (s_squad.sel.Has(i + 1)) { sx += c.pos[0]; sz += c.pos[2]; ++cnt; }
    }
    if (cnt) { cam_x = sx / (float)cnt; cam_z = sz / (float)cnt; }
}

}  // namespace md::slice
