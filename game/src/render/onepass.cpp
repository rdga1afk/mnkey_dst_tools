#include "ground_live_hdr.h"
#include "../load_hook.h"
#include "onepass.h"
#include "onepass_expo.h"
#include "cmaa2_pass.h"
#include "grass_pass.h"
#include "hub_spike.h"
#include "town_foliage.h"
#include "horizon_cull.h"
#include "town_buildings.h"
#include <monkey_dust/world/feature_scatter.h>
#include "npc_skin_live.h"
#include <monkey_dust/nav/nav_world.h>
#include "ground_live_driver.h"
#include "scene_render.h"
#include "sky_clouds.h"
#include "sky_moons.h"
#include "sky_panorama.h"
#include <monkey_dust/io/fcs_gamedata.h>
#include <monkey_dust/platform/window.h>
#include <monkey_dust/render/biome_layer_arrays.h>
#include <monkey_dust/render/gpu_device.h>
#include <monkey_dust/render/gpu_pipeline.h>
#include <monkey_dust/render/kenshi_sky.h>
#include <monkey_dust/world/terrain_lod_tree.h>
#include <monkey_dust/render/light_system.h>
#include <monkey_dust/render/terrain_quadtree_renderer.h>
#include <monkey_dust/world/biome_def.h>
#include <monkey_dust/world/ground_pack.h>
#include <monkey_dust/world/kbi1.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>
#ifdef MONKEY_DUST_EDITOR
#include "editor_screenshot.h"
#endif

extern bool  g_terrain_lod;
extern int   g_terrain_lod_mode, g_terrain_lod_plugin_ramp, g_terrain_lod_patch;
extern float g_terrain_lod_near_px, g_terrain_lod_far_px, g_terrain_lod_near_dist, g_terrain_lod_far_dist;

bool md_onepass_install_light(md::GroundLiveLightParams& out);
bool md_onepass_water_in_view(const MdCamera& cam, float aspect);   // npc_render_draw_scene.cpp
void md_onepass_water_depth(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* depth, int w, int h, const MdCamera& cam, float aspect);
void md_onepass_water_draw(SDL_GPURenderPass* rp, SDL_GPUCommandBuffer* cmd, const MdCamera& cam, float aspect, float now_s, float exposure);   // npc_render_draw_scene.cpp
void md_onepass_install_fog(md::GroundLiveFogParams& fp);
void md_onepass_hdr_params(md::GroundLiveHdrParams& hp, float& dt);

namespace onepass {
namespace {

struct FragU { float to_sun[4], sun_col[4], amb_col[4], cam_pos[4], tile[4], tile2[4]; };

struct State {
    SDL_GPUTexture* small_aa = nullptr;   // scale < 1: the scene target after FXAA, what the upscale reads
    GpuPipeline hub_lit, hub_lit_cut, hub_vl, hub_vl_cut, hub_vl_back, hub_back; int feat_n = 0; long long feat_tris = 0; int hub_lit_state = 0, hub_vl_state = 0; GpuPipeline::Desc hub_desc;
    GpuPipeline terrain, hub, hub_cut, sky, skydome, wfog_sky, copy, prepass, count, fxaa;
    md::BiomeLayerArrays arrays;
    const md::BiomeLayerSet* ground = nullptr;
    float tile[4] = { 1.f, 1.f, 1.f, 1.f }, slope_tile[2] = { 1.f, 1.f };
    GpuTexture blend;
    SDL_GPUTexture* depth = nullptr;
    SDL_GPUTexture* noise = nullptr;
    SDL_GPUSampler* nearest = nullptr; SDL_GPUSampler* linear = nullptr;
    int dw = 0, dh = 0;
    SDL_GPUTexture* hdr = nullptr;     // R14: the unexposed scene
    SDL_GPUTexture* color = nullptr;   // MD_ONEPASS_SCALE < 1: the scene target, stretched to the swapchain
    bool init = false, ground_tried = false;
    double cpu_ms = 0.0;
    int frames = 0;
    // rung 10: the install's ground program
    GpuPipeline install[4];   // by biome count - 1; install[0] also tells that the path is ready
    md::GroundLiveGroup groups[32];
    int group_count[32] = {}, group_slot[32] = {}, ngroups = 0, group_biomes_max = 0;
    bool group_pending[32] = {};   // the biome arrays are still loading: the camera's list stands in, no tile is baked from it
    md::GroundLiveFrame gf;
    md::GroundLiveGroup gg, gg1;   // gg1: gg as a one-biome group, for the tile program
    md::GroundLiveLightParams gl;
    int install_state = 0;   // 0 not tried, 1 ready, -1 failed
    GpuPipeline tile_draw[4], tile_bake[4], tile_cliff[4], tile_bake_nc[4], tile_merge, fogvol;
    SDL_GPUTexture* fogvol_tex = nullptr;
};
State g;

bool Flag(const char* name) { const char* e = getenv(name); return e && strcmp(e, "0") != 0; }   // a step of the agreed set: set and not "0"

// R14 (MD_ONEPASS_HDR=1): the scene goes unexposed into an RGBA16F target and the install's hdrfp4 passes expose it (luminance of the frame, adaptation, bloom, composite)
bool Hdr() { static const bool v = Flag("MD_ONEPASS_HDR"); return v; }
SDL_GPUTextureFormat SceneFormat() { return Hdr() ? SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT : SDL_GPU_TEXTUREFORMAT_INVALID; }   // INVALID = the swapchain's
// R14 arm B (MD_ONEPASS_EXPO=1): the scene stays RGBA8 and already exposed; after the frame its luminance is measured, divided by the exposure used in it,
// adapted as AdaptLuminance_fp4 does (on the CPU, from a read-back 1-2 frames old), and the next frame's md_exposure = key / adapted
bool Expo();   // live key "expo"
struct LumSlot { SDL_GPUTransferBuffer* tb = nullptr; SDL_GPUFence* fence = nullptr; float exposure = 0.f, dt = 0.f; };
struct Exposure : md::OnepassExposure { LumSlot slot[3]; int next = 0; };
Exposure g_expo;
float WeatherFogTest();   // -1: key "wfog" off; 0: the weather's own; > 0: the test distance (below, with the switches)
void InstallFog(md::GroundLiveFogParams& fp) {
    md_onepass_install_fog(fp);
    const float wtest = WeatherFogTest();
    if (wtest >= 0.f) {   // the weather fog (key "wfog"): the values the exe gives its fog programs (weather.h); "wfogtest" > 0: a Sand stream at that distance instead
        float amount = 0.f, distance = 0.f, rgb[3] = {};
        if (wtest > 0.f) { amount = 1.f; distance = wtest; rgb[0] = 0.914f; rgb[1] = 0.796f; rgb[2] = 0.620f; }   // record colour #e9cb9e
        else if (!SkyClouds::WeatherFogNow(amount, distance, rgb)) amount = 0.f;
        for (int i = 0; i < 3; ++i) fp.weather_colour[i] = rgb[i];
        fp.weather_colour[3] = amount; fp.weather_density = distance > 0.f ? 1.f / distance : 1.f;
        fp.sky_colour_w = md::KenshiSkySettings().GetMainLight(LightSystem::Get().current_hours).w;
    }
    if (Hdr()) fp.exposure = 1.f;
    else if (Expo()) { if (g_expo.used > 0.f) fp.exposure = g_expo.used; else g_expo.used = fp.exposure; }   // one value for every draw of the frame; the first frames keep the fixed one
}

void ExposureTake(SDL_GPUDevice* dev) {   // frame start: take the read-backs that are ready, oldest first
    md::GroundLiveHdrParams hp; float dt = 0.f; md_onepass_hdr_params(hp, dt);
    for (int k = 0; k < 3; ++k) {
        LumSlot& s = g_expo.slot[(g_expo.next + k) % 3];
        if (!s.fence || !SDL_QueryGPUFence(dev, s.fence)) continue;
        SDL_ReleaseGPUFence(dev, s.fence); s.fence = nullptr;
        if (const float* v = static_cast<const float*>(SDL_MapGPUTransferBuffer(dev, s.tb, false))) {
            md::OnepassExposureStep(g_expo, v[0], s.exposure, s.dt, hp.adaptation_rate, hp.min_luminance, hp.max_luminance, hp.exposure_key);
            SDL_UnmapGPUTransferBuffer(dev, s.tb);
        }
    }
    static int said = 0;
    if (++said % 100 == 0) fprintf(stderr, "[onepass] adapted luminance %.4f exposure %.4f\n", g_expo.adapted, g_expo.used);
}

void ExposureMeasure(SDL_GPUDevice* dev, SDL_GPUTexture* picture, int w, int h) {   // after the frame's submit
    LumSlot& s = g_expo.slot[g_expo.next];
    if (s.fence) return;   // the GPU is three frames behind: skip one measure
    if (!s.tb) { SDL_GPUTransferBufferCreateInfo bi{}; bi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD; bi.size = 4; s.tb = SDL_CreateGPUTransferBuffer(dev, &bi); }
    SDL_GPUCommandBuffer* cmd = s.tb ? SDL_AcquireGPUCommandBuffer(dev) : nullptr;
    if (!cmd) return;
    md::GroundLiveHdrParams hp; md_onepass_hdr_params(hp, s.dt);
    if (SDL_GPUTexture* lum = md::GroundLiveHdr::Get().MeasureLum(cmd, picture, w, h)) {
        SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureRegion reg{}; reg.texture = lum; reg.w = 1; reg.h = 1; reg.d = 1;
        SDL_GPUTextureTransferInfo dst{}; dst.transfer_buffer = s.tb; dst.pixels_per_row = 1; dst.rows_per_layer = 1;
        SDL_DownloadFromGPUTexture(cp, &reg, &dst);
        SDL_EndGPUCopyPass(cp);
        s.exposure = g_expo.used;
        s.fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
        g_expo.next = (g_expo.next + 1) % 3;
    } else SDL_SubmitGPUCommandBuffer(cmd);
}

// the switches a running game can change (md.onepass_set, comparisons in blocks); the starting values come from the variables
struct LiveSwitches { float near_live; bool vlight, grass; int aa; bool expo; int sky; int rocks; bool npc; float scale; bool water; bool wfog; float wfog_test; bool hublight; int hubvlight; float white; bool merge; bool ui; bool features; };   // aa: 0 off, 1 CMAA 2, 2 FXAA; sky: 0 flat colour, 1 install sky (alpha 0), 2 its dome in the luminance measure
LiveSwitches& Live() {
    static LiveSwitches s = [] {
        const char* n = getenv("MD_ONEPASS_NEARLIVE");
        const char* a = getenv("MD_ONEPASS_AA");
        return LiveSwitches{ n ? (float)atof(n) : 0.f, Flag("MD_ONEPASS_GRASSVLIGHT"), Flag("MD_ONEPASS_GRASS"), !a || !strcmp(a, "0") ? 0 : !strcmp(a, "fxaa") ? 2 : 1, Flag("MD_ONEPASS_EXPO"), getenv("MD_ONEPASS_SKY") ? atoi(getenv("MD_ONEPASS_SKY")) : 0, getenv("MD_ONEPASS_ROCKS") ? atoi(getenv("MD_ONEPASS_ROCKS")) : 0, Flag("MD_ONEPASS_NPC"), getenv("MD_ONEPASS_SCALE") ? (float)atof(getenv("MD_ONEPASS_SCALE")) : 1.f, Flag("MD_ONEPASS_WATER"), Flag("MD_ONEPASS_WFOG"), 0.f, Flag("MD_ONEPASS_HUBLIGHT"), 1, 0.f, Flag("MD_ONEPASS_MERGE"), Flag("MD_ONEPASS_UI"), Flag("MD_ONEPASS_FEATURES") };
    }();
    return s;
}
float WeatherFogTest() { return Live().wfog ? Live().wfog_test : -1.f; }

// MD_ONEPASS_FULL=1: the whole agreed set (coordinator 8258414705). A variable already set wins, so one step is turned off by its own: =0 (MD_ONEPASS_OWNDEF= for fog volume and exposure, MD_ONEPASS_FIF=1).
void ApplyFullSet() {
    static const char* set[][2] = { {"MD_ONEPASS", "1"}, {"MD_ONEPASS_RUNG", "11"}, {"MD_ONEPASS_TILES", "1"}, {"MD_ONEPASS_TILECAPS", "850,260,70,30,4"}, {"MD_ONEPASS_TILEDENS", "0.9"},
        {"MD_ONEPASS_BUDGET", "0.15"}, {"MD_ONEPASS_NEARLIVE", "30"}, {"MD_ONEPASS_OWNDEF", "OWN_FOGVOL"}, {"MD_ONEPASS_ALPHA", "1"}, {"MD_ONEPASS_GRASS", "1"}, {"MD_ONEPASS_GRASSVLIGHT", "1"}, {"MD_ONEPASS_FIF", "2"},
        {"MD_ONEPASS_EXPO", "1"}, {"MD_ONEPASS_AA", "fxaa"}, {"MD_ONEPASS_SKY", "2"}, {"MD_ONEPASS_ROCKS", "1"}, {"MD_ONEPASS_NPC", "1"}, {"MD_ONEPASS_WATER", "1"}, {"MD_ONEPASS_MERGE", "1"}, {"MD_ONEPASS_HUBLIGHT", "1"}, {"MD_ONEPASS_WFOG", "1"}, {"MD_ONEPASS_UI", "1"}, {"MD_ONEPASS_FEATURES", "1"} };
    if (Flag("MD_ONEPASS_FULL")) for (const auto& v : set) setenv(v[0], v[1], 0);
}


// DE-395 D1: baked ground tiles per terrain node (MD_ONEPASS_TILES=1, rung 11). Five size classes, one pair of texture arrays each; a node keeps its
// layer until the class runs out (oldest first). Step 1: every missing tile is baked before the frame draws.
bool Tiles() { static const bool on = Flag("MD_ONEPASS_TILES"); return on; }
struct TileClass { int side, cap, used, levels; SDL_GPUTexture* albedo; SDL_GPUTexture* normal; };
TileClass g_tc[5] = { { 64, 1200 }, { 128, 600 }, { 256, 220 }, { 512, 80 }, { 1024, 16 } };   // layers per class (MD_ONEPASS_TILECAPS=a,b,c,d,e)
struct TileSlot { float ox, oz, size; uint32_t frame; };
TileSlot g_slot[5][2048];
struct NodeTile { uint8_t cls, boosted; uint16_t layer; bool cliff, live, coarse; };   // live: no tile yet, drawn by the material program; coarse: the tile is a smaller class than wanted
bool CliffLive() { static const bool v = getenv("MD_ONEPASS_CLIFFLIVE") != nullptr; return v; }   // steep nodes: cliffs sampled at draw instead of a bigger tile
double g_extra_mtex = 0.0;   // texels the steep-node rule adds, last frame
NodeTile g_node_tile[md::TerrainLodTree::kMaxNodes];
uint32_t g_tile_frame = 0;
bool g_merged = false;                                       // this frame's nodes are in merged order (key "merge")
uint8_t g_node_group[md::TerrainLodTree::kMaxNodes];         // merged order: the biome group of a node drawn on its own
const md::TerrainLodNode* g_nodes = nullptr;   // this frame's nodes, for the per-node draws
int g_baked = 0;
int g_frame_baked = 0; double g_frame_texels = 0.0; int g_frame_draws = 0;   // this frame, for the MD_ONEPASS_CPULOG line
long g_stat_live = 0, g_stat_coarse = 0, g_stat_want[5] = {};
double g_stat_live_area = 0.0;

// the slots of a class chained by (origin, size): a search a node a class a frame over up to 1200 slots took 4-11 % of the render thread
constexpr int kTileHash = 4096;
int16_t g_tile_head[5][kTileHash], g_tile_next[5][2048];
bool g_tile_in[5][2048];
uint32_t TileHash(float ox, float oz, float size) {
    uint32_t a, b, c; std::memcpy(&a, &ox, 4); std::memcpy(&b, &oz, 4); std::memcpy(&c, &size, 4);
    return ((a * 0x9E3779B1u) ^ (b * 0x85EBCA77u) ^ (c * 0xC2B2AE3Du)) >> 20;
}
void SetSlot(int c, int layer, const TileSlot& v) {
    static const bool init = [] { std::memset(g_tile_head, 0xff, sizeof(g_tile_head)); return true; }();
    (void)init;
    if (g_tile_in[c][layer]) {
        const TileSlot& o = g_slot[c][layer];
        for (int16_t* at = &g_tile_head[c][TileHash(o.ox, o.oz, o.size)]; *at >= 0; at = &g_tile_next[c][*at])
            if (*at == layer) { *at = g_tile_next[c][layer]; break; }
    }
    g_slot[c][layer] = v;
    int16_t& head = g_tile_head[c][TileHash(v.ox, v.oz, v.size)];
    g_tile_next[c][layer] = head; head = (int16_t)layer; g_tile_in[c][layer] = true;
}
int FindTileLinear(int c, const md::TerrainLodNode& n) {
    for (int i = 0; i < g_tc[c].used; ++i) if (g_slot[c][i].ox == n.origin_x && g_slot[c][i].oz == n.origin_z && g_slot[c][i].size == n.size) return i;
    return -1;
}
int FindTile(int c, const md::TerrainLodNode& n) {
    if (g_tc[c].used == 0) return -1;
    int found = -1;   // the lowest matching slot, as the linear search returned
    for (int i = g_tile_head[c][TileHash(n.origin_x, n.origin_z, n.size)]; i >= 0; i = g_tile_next[c][i])
        if (g_slot[c][i].ox == n.origin_x && g_slot[c][i].oz == n.origin_z && g_slot[c][i].size == n.size && (found < 0 || i < found)) found = i;
    static const bool check = getenv("MD_ONEPASS_FINDCHECK") != nullptr;   // test: both searches for every call
    if (check) {
        static uint64_t calls = 0, differ = 0;
        differ += FindTileLinear(c, n) != found;
        if (++calls % 100000 == 0) fprintf(stderr, "[onepass] findcheck: %llu calls, %llu differ\n", (unsigned long long)calls, (unsigned long long)differ);
    }
    return found;
}

// the node's mesh from above into rows [y0, y1) of one mip of its layer: the vertex program's inputs are exactly the live ones (same heights, normals, stitching)
bool BakeRows(SDL_GPUCommandBuffer* cmd, const md::TerrainLodNode& n, int instance, const md::GroundLiveGroup& grp, const TileClass& t, int layer, bool cliff, int l, int y0, int y1) {
    SceneRender& sr = SceneRender::Get();
    if (grp.biome_count < 1 || grp.biome_count > 4) return false;
    // column-major: x over the node -> -1..1, z over the node -> 1..-1 (row 0 = the z minimum), depth constant
    float top[16] = {};
    top[0] = 2.f / n.size; top[12] = -2.f * n.origin_x / n.size - 1.f; top[9] = -2.f / n.size; top[13] = 2.f * n.origin_z / n.size + 1.f; top[14] = 0.5f; top[15] = 1.f;
    const int side = t.side >> l;   // every mip is baked by the program itself at its own texel density
    SDL_GPUColorTargetInfo ct[2] = {};
    ct[0].texture = t.albedo; ct[1].texture = t.normal;
    for (auto& c : ct) { c.layer_or_depth_plane = (Uint32)layer; c.mip_level = (Uint32)l; c.load_op = y0 == 0 && y1 == side ? SDL_GPU_LOADOP_DONT_CARE : SDL_GPU_LOADOP_LOAD; c.store_op = SDL_GPU_STOREOP_STORE; }
    SDL_GPURenderPass* rp = SDL_BeginGPURenderPass(cmd, ct, 2, nullptr);
    if (!rp) return false;
    g_frame_texels += (double)side * (double)(y1 - y0);
    sr.terrain_quadtree_renderer_.BeginBatchedLod(rp, cmd, sr.terrain_granite_hmap, top, sr.granite_abs_cam_[0], sr.granite_abs_cam_[1], sr.granite_abs_cam_[2]);
    SDL_BindGPUGraphicsPipeline(rp, (cliff ? g.tile_bake_nc : g.tile_bake)[grp.biome_count - 1].SDLPipeline());
    md::GroundLiveDriver::Get().Pass().OnePassBakeBind(rp, cmd, g.gf, grp, side, cliff);
    const SDL_Rect rows = { 0, y0, side, y1 - y0 };
    SDL_SetGPUScissor(rp, &rows);
    sr.terrain_quadtree_renderer_.DrawBatchedLod(rp, cmd, 1);   // binds the index buffer; node 0 falls outside this tile's square unless it is the node
    if (instance > 0) SDL_DrawGPUIndexedPrimitives(rp, (Uint32)sr.terrain_quadtree_renderer_.LodTrianglesPerNode() * 3, 1, 0, 0, (Uint32)instance);
    SDL_EndGPURenderPass(rp);
    return true;
}

void BakeTile(SDL_GPUCommandBuffer* cmd, const md::TerrainLodNode& n, int instance, const md::GroundLiveGroup& grp, const TileClass& t, int layer, bool cliff) {
    for (int l = 0; l < t.levels; ++l) BakeRows(cmd, n, instance, grp, t, layer, cliff, l, 0, t.side >> l);
}

// a tile that costs more than one frame's budget: baked in rows over several frames; the node keeps its old tile until the last row
struct StripJob { bool active, cliff; int cls, layer, level, row; float ox, oz, size; };
StripJob g_job = {};

// texels of a whole tile with its mips
float TileTexels(int side) { return (float)side * (float)side * 1.34f; }

// false: the node is no longer drawn (or its biomes are loading) and the job is dropped
bool ContinueStrips(SDL_GPUCommandBuffer* cmd, const md::TerrainLodNode* nodes, int count, float& credit) {
    int i = 0, k = 0, first = 0;
    for (; i < count; ++i) {
        while (k < g.ngroups - 1 && i >= first + g.group_count[k]) first += g.group_count[k++];
        if (nodes[i].origin_x == g_job.ox && nodes[i].origin_z == g_job.oz && nodes[i].size == g_job.size) break;
    }
    if (i == count || g.group_pending[k]) return false;
    const TileClass& t = g_tc[g_job.cls];
    // MD_ONEPASS_NOSTRIPS (measurement): the same layers in the same order, each tile whole in one frame
    static const bool whole = getenv("MD_ONEPASS_NOSTRIPS") != nullptr;
    while (g_job.level < t.levels && (whole || credit > 0.f)) {
        const int side = t.side >> g_job.level;
        // in multiples of four rows: the 2x2 fragment quads stay whole
        const int rows = whole ? side - g_job.row : std::min(side - g_job.row, std::max(4, ((int)(credit / (float)side) / 4) * 4));
        if (!BakeRows(cmd, nodes[i], i, g.groups[k], t, g_job.layer, g_job.cliff, g_job.level, g_job.row, g_job.row + rows)) return false;
        credit -= (float)side * (float)rows;
        g_job.row += rows;
        if (g_job.row >= side) { g_job.row = 0; ++g_job.level; }
    }
    if (g_job.level >= t.levels) {
        SetSlot(g_job.cls, g_job.layer, { g_job.ox, g_job.oz, g_job.size, g_tile_frame });
        g_job.active = false;
        ++g_baked; ++g_frame_baked;
        g_node_tile[i].cls = (uint8_t)g_job.cls; g_node_tile[i].layer = (uint16_t)g_job.layer; g_node_tile[i].live = false; g_node_tile[i].coarse = false;
    }
    return true;
}

void UpdateTiles(SDL_GPUDevice* dev, SDL_GPUCommandBuffer* cmd, const md::TerrainLodNode* nodes, int count, const float cam[3]) {
    SceneRender& sr = SceneRender::Get();
    md::GroundLivePass& pass = md::GroundLiveDriver::Get().Pass();
    static const float dens = getenv("MD_ONEPASS_TILEDENS") ? (float)atof(getenv("MD_ONEPASS_TILEDENS")) : 1.f;
    if (!g_tc[0].albedo) {
        if (const char* e = getenv("MD_ONEPASS_TILECAPS")) { int v[5]; if (sscanf(e, "%d,%d,%d,%d,%d", &v[0], &v[1], &v[2], &v[3], &v[4]) == 5) for (int c = 0; c < 5; ++c) g_tc[c].cap = std::max(1, std::min(2048, v[c])); }
        double mib = 0.0;
        for (TileClass& t : g_tc) {
            SDL_GPUTextureCreateInfo i{}; i.type = SDL_GPU_TEXTURETYPE_2D_ARRAY; i.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
            i.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER; i.width = i.height = (Uint32)t.side; i.layer_count_or_depth = (Uint32)t.cap;
            i.num_levels = 1; while ((t.side >> i.num_levels) >= 4) ++i.num_levels;
            t.levels = (int)i.num_levels;
            t.albedo = SDL_CreateGPUTexture(dev, &i); t.normal = SDL_CreateGPUTexture(dev, &i);
            if (!t.albedo || !t.normal) { fprintf(stderr, "[onepass] ERROR tile arrays\n"); return; }
            mib += 2.0 * 4.0 * t.side * t.side * t.cap * 4.0 / 3.0 / 1048576.0;
        }
        fprintf(stderr, "[onepass] tile arrays %.0f MiB\n", mib);
    }
    const TerrainWorldHeightmap& hm = sr.terrain_granite_hmap;
    const float hmv[4] = { hm.HeightMin(), hm.HeightMax(), hm.WorldExtent(), (float)hm.Resolution() };
    ++g_tile_frame;
    g_extra_mtex = 0.0;
    if (g_job.active) g_slot[g_job.cls][g_job.layer].frame = g_tile_frame;   // the layer being filled is not to be taken
    // bake budget in million texels a frame (all mips), 0 = bake everything wanted at once
    static const float budget_set = getenv("MD_ONEPASS_BUDGET") ? (float)atof(getenv("MD_ONEPASS_BUDGET")) * 1e6f : 0.f;
    const float budget = budget_set * (md::load::g_loading ? 8.f : 1.f);   // behind the loading picture nobody waits for a smooth frame
    static const unsigned stop_after = getenv("MD_ONEPASS_NOBAKE_AFTER") ? (unsigned)atoi(getenv("MD_ONEPASS_NOBAKE_AFTER")) : 0u;   // measurement: the draw cost without the bake
    struct Want { float pri; int node, group, cls; };
    static Want want_list[md::TerrainLodTree::kMaxNodes];
    int nwant = 0;
    int k = 0, first = 0;
    for (int i = 0; i < count; ++i) {
        while (k < g.ngroups - 1 && i >= first + g.group_count[k]) first += g.group_count[k++];
        const md::TerrainLodNode& n = nodes[i];
        const float dx = std::max({ n.origin_x - cam[0], cam[0] - (n.origin_x + n.size), 0.f }), dz = std::max({ n.origin_z - cam[2], cam[2] - (n.origin_z + n.size), 0.f });
        const float want = dens * n.size / (std::sqrt(dx * dx + dz * dz + 40.f * 40.f) * 0.00107f);
        int c = 0; while (c < 4 && g_tc[c].side - 8 < want) ++c;
        static const float steep = getenv("MD_ONEPASS_STEEP") ? (float)atof(getenv("MD_ONEPASS_STEEP")) : 0.6f;
        const bool is_steep = (n.y_max - n.y_min) > steep * n.size, cliff = CliffLive() && is_steep;
        const bool boosted = !CliffLive() && c < 4 && is_steep;
        if (boosted) { g_extra_mtex += 0.75e-6 * g_tc[c + 1].side * g_tc[c + 1].side; ++c; }
        // near ground needs far more texels than any tile: within this many metres a node is drawn by the material program
        const float near_live = Live().near_live;
        const float dy = std::max({ n.y_min - cam[1], cam[1] - n.y_max, 0.f });
        if (near_live > 0.f && dx * dx + dy * dy + dz * dz < near_live * near_live) { g_node_tile[i] = { 0, 1, 0, cliff, true, false }; continue; }
        // the tile it has now: the wanted class or bigger, else the biggest smaller one
        int layer = -1, got = c;
        for (int up = c; up < 5 && layer < 0; ++up) if ((layer = FindTile(up, n)) >= 0) got = up;
        for (int down = c - 1; down >= 0 && layer < 0; --down) if ((layer = FindTile(down, n)) >= 0) got = down;
        ++g_stat_want[c];
        const bool have = layer >= 0, coarse = have && got < c;
        if (have) g_slot[got][layer].frame = g_tile_frame;
        g_node_tile[i] = { (uint8_t)(have ? got : c), (uint8_t)(boosted ? 2 : 1), (uint16_t)(have ? layer : 0), cliff, !have, coarse };
        // missing tiles first, then the coarse ones, each the nearer (the larger wanted) first
        if ((!have || coarse) && !g.group_pending[k]) want_list[nwant++] = { (have ? 0.f : 1e7f) + want, i, k, c };
    }
    std::sort(want_list, want_list + nwant, [](const Want& a, const Want& b) { return a.pri > b.pri; });
    // the budget is an average: a tile bigger than it is baked whole and the frames after it pay it off
    static float credit = 0.f;
    credit = std::min(credit + budget, budget);
    // missing tiles: whole, never bigger than a frame's budget (an upgrade by rows follows)
    int fit = 4;
    while (budget > 0.f && fit > 0 && TileTexels(g_tc[fit].side) > budget) --fit;
    for (int w = 0; w < nwant; ++w) {
        const int i = want_list[w].node;
        const md::TerrainLodNode& n = nodes[i];
        const bool missing = g_node_tile[i].live;
        // the first version of a missing tile is one size smaller: a quarter of the cost, sharpened later
        int c = budget > 0.f && missing && want_list[w].cls > 0 ? want_list[w].cls - 1 : want_list[w].cls;
        if (missing) c = std::min(c, fit);
        if (budget > 0.f && credit <= 0.f) break;
        if (stop_after && g_tile_frame > stop_after) break;
        const bool by_rows = budget > 0.f && !missing && c > fit;
        if (by_rows && g_job.active) continue;   // one at a time
        // the wanted class, else the nearest one with a free or stale layer (never one drawn this frame)
        int layer = -1, got = c;
        const int order[9] = { c, c - 1, c + 1, c - 2, c + 2, c - 3, c + 3, c - 4, c + 4 };
        for (int o = 0; o < 9 && layer < 0; ++o) {
            const int cl = order[o];
            if (cl < 0 || cl > 4) continue;
            if (!missing && cl <= g_node_tile[i].cls) continue;   // an upgrade has to be bigger than what it has
            if (missing && cl > fit) continue;
            TileClass& t = g_tc[cl];
            if (t.used < t.cap) { layer = t.used++; got = cl; break; }
            int old = 0; for (int j = 1; j < t.cap; ++j) if (g_slot[cl][j].frame < g_slot[cl][old].frame) old = j;
            if (g_slot[cl][old].frame != g_tile_frame) { layer = old; got = cl; }
        }
        if (layer < 0) continue;
        TileClass& t = g_tc[got];
        if (by_rows && TileTexels(t.side) > budget) {
            SetSlot(got, layer, { n.origin_x, n.origin_z, -1.f, g_tile_frame });   // reserved: not found until complete
            g_job = { true, g_node_tile[i].cliff, got, layer, 0, 0, n.origin_x, n.origin_z, n.size };
            continue;
        }
        SetSlot(got, layer, { n.origin_x, n.origin_z, n.size, g_tile_frame });
        BakeTile(cmd, n, i, g.groups[want_list[w].group], t, layer, g_node_tile[i].cliff);
        ++g_baked; ++g_frame_baked;
        credit -= TileTexels(t.side);
        g_node_tile[i].cls = (uint8_t)got; g_node_tile[i].layer = (uint16_t)layer; g_node_tile[i].live = false; g_node_tile[i].coarse = got < want_list[w].cls;
    }
    // what the missing tiles left of this frame's budget goes to the tile being filled by rows
    if (g_job.active && credit > 0.f && !(stop_after && g_tile_frame > stop_after) && !ContinueStrips(cmd, nodes, count, credit)) g_job.active = false;
    // share of the ground drawn by the material program for lack of a tile: by node area over distance squared (an estimate, not counted pixels)
    float area_all = 0.f, area_live = 0.f;
    for (int i = 0; i < count; ++i) {
        const md::TerrainLodNode& n = nodes[i];
        const float dx = std::max({ n.origin_x - cam[0], cam[0] - (n.origin_x + n.size), 0.f }), dz = std::max({ n.origin_z - cam[2], cam[2] - (n.origin_z + n.size), 0.f }), dy = std::max({ n.y_min - cam[1], cam[1] - n.y_max, 0.f });
        const float a = n.size * n.size / std::max(dx * dx + dy * dy + dz * dz, 100.f);
        area_all += a; if (g_node_tile[i].live) area_live += a;
    }
    g_stat_live_area += area_all > 0.f ? area_live / area_all : 0.f;
    int frame_live = 0;
    for (int i = 0; i < count; ++i) { frame_live += g_node_tile[i].live; g_stat_coarse += g_node_tile[i].coarse; }
    g_stat_live += frame_live;
    static bool filled = false;   // from an empty cache (start or teleport): frames until every node has a tile
    if (!filled && count > 0 && frame_live == 0) { filled = true; fprintf(stderr, "[onepass] every node has a tile after %u frames\n", g_tile_frame); }
    if (g_tile_frame % 100 == 0) { fprintf(stderr, "[onepass] nodes a frame without a tile %.1f, coarse %.1f\n", g_stat_live / 100.0, g_stat_coarse / 100.0); g_stat_live = g_stat_coarse = 0;
        fprintf(stderr, "[onepass] live ground share by area %.2f%%\n", g_stat_live_area); g_stat_live_area = 0.0;   // sum of 100 frames' fractions = the mean in percent
        fprintf(stderr, "[onepass] wanted a frame by side 64..1024: %.0f %.0f %.0f %.0f %.0f\n", g_stat_want[0] / 100.0, g_stat_want[1] / 100.0, g_stat_want[2] / 100.0, g_stat_want[3] / 100.0, g_stat_want[4] / 100.0); for (long& v : g_stat_want) v = 0;
        fprintf(stderr, "[onepass] extra %.1f M texels; tiles baked %d, held %d %d %d %d %d\n", g_extra_mtex, g_baked, g_tc[0].used, g_tc[1].used, g_tc[2].used, g_tc[3].used, g_tc[4].used); g_baked = 0; }
}

int Rung() {
    static const int r = getenv("MD_ONEPASS_RUNG") ? std::max(0, std::min(11, atoi(getenv("MD_ONEPASS_RUNG")))) : 8;
    return r;
}

bool FogVolume() { static const bool v = [] { const char* e = getenv("MD_ONEPASS_OWNDEF"); return e && strstr(e, "OWN_FOGVOL"); }(); return v; }

bool AlphaTest() { static const bool v = Flag("MD_ONEPASS_ALPHA"); return v; }

bool Cover() {
    static const bool on = getenv("MD_ONEPASS_COVER") && getenv("MD_ONEPASS_COVER")[0] == '1';
    return on;
}

// share of the pixels some geometry was drawn on (depth below the clear value), MD_ONEPASS_COVER=1
void PrintCover(SDL_GPUDevice* dev) {
    SDL_GPUTransferBufferCreateInfo bi{}; bi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD; bi.size = (Uint32)g.dw * (Uint32)g.dh * 4u;
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(dev, &bi);
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(dev);
    if (!tb || !cmd) return;
    SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureRegion reg{}; reg.texture = g.depth; reg.w = (Uint32)g.dw; reg.h = (Uint32)g.dh; reg.d = 1;
    SDL_GPUTextureTransferInfo dst{}; dst.transfer_buffer = tb; dst.pixels_per_row = (Uint32)g.dw; dst.rows_per_layer = (Uint32)g.dh;
    SDL_DownloadFromGPUTexture(cp, &reg, &dst);
    SDL_EndGPUCopyPass(cp);
    if (auto fence = md::GpuDevice::Get().SubmitAndAcquireFence(cmd)) { md::GpuDevice::Get().WaitForFence(fence); md::GpuDevice::Get().ReleaseFence(fence); }
    if (const float* d = static_cast<const float*>(SDL_MapGPUTransferBuffer(dev, tb, false))) {
        long n = 0;
        for (long i = 0; i < (long)g.dw * g.dh; ++i) n += d[i] < 1.f;
        fprintf(stderr, "[onepass] covered %.2f %% of %dx%d\n", 100.0 * n / ((double)g.dw * g.dh), g.dw, g.dh);
        SDL_UnmapGPUTransferBuffer(dev, tb);
    }
    SDL_ReleaseGPUTransferBuffer(dev, tb);
}

// A1 switches: MD_ONEPASS_PREPASS=1 lays the ground depth first and shades with depth EQUAL; MD_ONEPASS_COUNT=1 replaces the ground shading by the fragment counter
bool AntiAlias() { return Live().aa != 0; }
bool Fxaa() { return Live().aa == 2; }
bool Expo() { return Live().expo && !Hdr(); }   // MD_ONEPASS_AA: any value but "fxaa" = CMAA 2
bool Prepass() { static const bool on = getenv("MD_ONEPASS_PREPASS") != nullptr; return on; }
bool CountMode() { static const bool on = getenv("MD_ONEPASS_COUNT") != nullptr; return on; }
void GroundDepthState(GpuPipeline::Desc& t) {
    if (Prepass()) { t.raster.depth_write = false; t.raster.depth_compare_op = SDL_GPU_COMPAREOP_EQUAL; }
}

int Layers() {
    static const int n = getenv("MD_ONEPASS_LAYERS") && atoi(getenv("MD_ONEPASS_LAYERS")) == 1 ? 1 : 3;
    return n;
}

void InitPipelines(SDL_GPUDevice* dev) {
    GpuPipeline::Desc t;
    t.color_format = SceneFormat();
    t.layout.count = 0;
    t.raster.depth_test = true; t.raster.depth_write = true; t.raster.cull_back = false;
    t.has_depth_target = true;
    t.vert_uniform_bufs = 1; t.vert_samplers = 5;
    t.vert_path = "shaders/terrain_quadtree_batched_lod.vert"; t.frag_path = "shaders/onepass_terrain.frag";
    t.frag_uniform_bufs = 1; t.frag_samplers = 3;
    {
        GpuPipeline::Desc d = t;
        d.frag_uniform_bufs = 0; d.frag_samplers = 0;
        d.frag_path = "shaders/onepass_depth.frag"; d.raster.color_write = false;
        if (!g.prepass.Create(d)) fprintf(stderr, "[onepass] ERROR prepass pipeline\n");
        GpuPipeline::Desc c = d;
        c.raster.color_write = true; c.raster.blend_enable = true; c.frag_path = "shaders/onepass_count.frag";
        GroundDepthState(c);
        if (!g.count.Create(c)) fprintf(stderr, "[onepass] ERROR count pipeline\n");
        GroundDepthState(t);
    }
    if (!g.terrain.Create(t)) fprintf(stderr, "[onepass] ERROR terrain pipeline\n");

    GpuPipeline::Desc h;
    h.color_format = SceneFormat();
    h.vert_path = "shaders/onepass_hub.vert"; h.frag_path = "shaders/onepass_hub.frag";
    h.layout.count = 4; h.layout.stride = 36;
    h.layout.attribs[0] = { 0, 0, GpuAttribFmt::F3 }; h.layout.attribs[1] = { 1, 12, GpuAttribFmt::F3 };
    h.layout.attribs[2] = { 2, 24, GpuAttribFmt::F2 }; h.layout.attribs[3] = { 3, 32, GpuAttribFmt::F1 };
    h.layout.inst_count = 2; h.layout.inst_stride = 32;
    h.layout.inst_attribs[0] = { 4, 0, GpuAttribFmt::F4 }; h.layout.inst_attribs[1] = { 5, 16, GpuAttribFmt::F4 };
    h.raster.depth_test = true; h.raster.depth_write = true; h.raster.cull_back = false;
    h.has_depth_target = true;
    h.vert_uniform_bufs = 1; h.frag_uniform_bufs = 1; h.frag_samplers = 3;
    g.hub_desc = h;
    if (!g.hub.Create(h)) fprintf(stderr, "[onepass] ERROR building pipeline\n");
    { GpuPipeline::Desc hb = h; hb.raster.cull_back = true; if (!g.hub_back.Create(hb)) fprintf(stderr, "[onepass] ERROR culled building pipeline\n"); }   // map features
    {   // R13: cut-outs (MD_ONEPASS_ALPHA=1); without it every building part is solid
        GpuPipeline::Desc hc = h;
        hc.frag_path = "shaders/onepass_hub_cut.frag"; hc.frag_samplers = 4;
        if (!g.hub_cut.Create(hc)) fprintf(stderr, "[onepass] ERROR cut-out building pipeline\n");
    }

    GpuPipeline::Desc s;
    s.color_format = SceneFormat();
    s.layout.count = 0;
    s.raster.depth_test = true; s.raster.depth_write = false; s.raster.cull_back = false;
    s.has_depth_target = true;
    s.vert_path = "shaders/onepass_fs.vert"; s.frag_path = "shaders/onepass_sky.frag";
    if (!g.sky.Create(s)) fprintf(stderr, "[onepass] ERROR sky pipeline\n");
    {   // the install sky: panorama dome of sky_kenshi.frag behind everything
        GpuPipeline::Desc d = s;
        d.vert_path = "shaders/onepass_skydome.vert"; d.frag_path = "shaders/sky_kenshi.frag"; d.frag_samplers = 1; d.frag_uniform_bufs = 1;
        if (!g.skydome.Create(d)) fprintf(stderr, "[onepass] ERROR sky dome pipeline\n");
        d.frag_path = "shaders/onepass_wfog.frag"; d.frag_samplers = 0; d.raster.blend_enable = true; d.color_rgb_only = true;
        if (!g.wfog_sky.Create(d)) fprintf(stderr, "[onepass] ERROR weather fog sky pipeline\n");
    }
    s.raster.depth_test = false; s.frag_path = "shaders/onepass_copy.frag"; s.frag_samplers = 1;
    if (!g.copy.Create(s)) fprintf(stderr, "[onepass] ERROR copy pipeline\n");

    SDL_GPUSamplerCreateInfo si{};
    g.nearest = SDL_CreateGPUSampler(dev, &si);
    {   // DE-398 FXAA: onto the swapchain, no depth
        GpuPipeline::Desc f = s;
        f.color_format = SDL_GPU_TEXTUREFORMAT_INVALID;
        f.frag_path = "shaders/onepass_fxaa.frag"; f.has_depth_target = false;
        if (!g.fxaa.Create(f)) fprintf(stderr, "[onepass] ERROR FXAA pipeline\n");
        si.min_filter = si.mag_filter = SDL_GPU_FILTER_LINEAR; si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        g.linear = SDL_CreateGPUSampler(dev, &si);
    }
}

// the rung-1 source: a screen-size RGBA8 texture of noise (an uploaded pattern does not compress)
void InitNoise(SDL_GPUDevice* dev, SDL_GPUCommandBuffer* cmd) {
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D; ti.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER; ti.width = 1920; ti.height = 1080; ti.layer_count_or_depth = 1; ti.num_levels = 1;
    g.noise = SDL_CreateGPUTexture(dev, &ti);
    SDL_GPUTransferBufferCreateInfo bi{};
    bi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD; bi.size = 1920u * 1080u * 4u;
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(dev, &bi);
    if (!g.noise || !tb) { fprintf(stderr, "[onepass] ERROR noise texture\n"); return; }
    if (uint32_t* p = static_cast<uint32_t*>(SDL_MapGPUTransferBuffer(dev, tb, false))) {
        uint32_t x = 0x12345678u;
        for (int i = 0; i < 1920 * 1080; ++i) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; p[i] = x | 0xFF000000u; }
        SDL_UnmapGPUTransferBuffer(dev, tb);
    }
    SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureTransferInfo src{}; src.transfer_buffer = tb;
    SDL_GPUTextureRegion dst{}; dst.texture = g.noise; dst.w = 1920; dst.h = 1080; dst.d = 1;
    SDL_UploadToGPUTexture(cp, &src, &dst, false);
    SDL_EndGPUCopyPass(cp);
    SDL_ReleaseGPUTransferBuffer(dev, tb);
}

// the ground layer arrays of the biome under the camera (one biome for the whole view)
void LoadGround(float abs_x, float abs_z) {
    g.ground_tried = true;
    const std::string dir = BiomeRegistry::ResolveKenshiDir();
    md::Kbi1 kbi;
    md::fcs::Install inst(dir); md::fcs::LoadOrder order; md::fcs::Error err; md::fcs::GameDataContainer gd;
    if (dir.empty() || !kbi.Load(dir + "/data/newland/land/blendinfo.dat") || !inst.LoadOrderFor(order, err) || !gd.Load(order, err)) {
        fprintf(stderr, "[onepass] ERROR no ground data\n");
        return;
    }
    md::load::Step("onepass ground data");
    const float cx = (abs_x - 14745.6f) * 10.f, cz = (abs_z - 14745.6f) * 10.f;
    const md::PatchBiomes pb = kbi.Query(cx, cz, cx, cz);
    for (const md::fcs::GameData* rec : gd.OfType(md::fcs::ITEM_BIOMES)) {
        md::fcs::Record r; r.kind = rec->kind; r.name = rec->name;
        for (const auto& kv : rec->floats) r.floats.emplace_back(kv.first, kv.second);
        for (const auto& kv : rec->ints) r.ints.emplace_back(kv.first, kv.second);
        int raw = 0; bool has = false;
        for (const auto& kv : r.ints) if (kv.first == "index") { raw = kv.second; has = true; }
        if (!has || pb.count < 1 || raw != pb.ids[0]) continue;
        const md::GroundPack p = md::PackGroundBiome(r);
        g.tile[0] = p.scalesB[0]; g.tile[1] = p.scalesB[1]; g.tile[2] = p.scalesA[2]; g.tile[3] = p.scalesA[3];
        g.slope_tile[0] = p.scalesA[0]; g.slope_tile[1] = p.scalesA[1];
        if (!g.blend.InitFromFile((dir + "/data/newland/land/blendmap.png").c_str())) { fprintf(stderr, "[onepass] ERROR no blend map\n"); return; }
        const BiomeDef& d = BiomeRegistry::Get().ForColor((uint8_t)(raw >> 16), (uint8_t)(raw >> 8), (uint8_t)raw);
        g.arrays.SetBudgetBytes(512ull << 20);
        if (d.biome_id >= 0) g.ground = g.arrays.Acquire(d.biome_id, 0);
        fprintf(stderr, "[onepass] ground biome '%s' (registry %d) tiling base %.3f %.3f cliff %.3f %.3f: %s\n", rec->name.c_str(), d.biome_id,
                g.tile[0], g.tile[1], g.tile[2], g.tile[3], g.ground ? "loaded" : "FAILED");
        return;
    }
    fprintf(stderr, "[onepass] ERROR no BIOMES record for the camera position\n");
}

// the frame's terrain nodes: the selection of the normal path (npc_render_frame_prep.cpp), without its ground slots; front_to_back = its MD_LOD_SORT order
int SelectNodes(md::TerrainLodNode* out, int max_out, float viewport_px, bool front_to_back) {
    SceneRender& sr = SceneRender::Get();
    sr.terrain_quadtree_renderer_.SetLodPatch(g_terrain_lod_patch);
    if (!g_terrain_lod || !sr.terrain_quadtree_renderer_.RequestLod(sr.terrain_granite_hmap)) return 0;
    md::TerrainLodParams lp;
    lp.plugin_ramp = g_terrain_lod_plugin_ramp != 0;
    lp.near_px = g_terrain_lod_near_px; lp.far_px = g_terrain_lod_far_px;
    { static const float k = getenv("MD_ONEPASS_LODSCALE") ? (float)atof(getenv("MD_ONEPASS_LODSCALE")) : 1.f; lp.near_px *= k; lp.far_px *= k; }   // measurement: a coarser mesh, the same shading
    lp.near_dist = g_terrain_lod_near_dist; lp.far_dist = g_terrain_lod_far_dist;
    lp.max_render_distance = md::ViewFarClipM();
    lp.viewport_px = viewport_px;
    if (md::GroundLiveDriver::Wanted()) { const char* e = getenv("MD_GROUND_LIVE_MINL"); lp.min_level = e ? atoi(e) : 5; }
    int n = sr.terrain_quadtree_renderer_.SelectLod(sr.granite_abs_cam_, sr.terrain_frustum_planes_, lp, out, max_out);
    if (g_terrain_lod_mode == 1) n = md::RestrictLodNodes(out, n, max_out, g_terrain_lod_patch == 64 ? 3 : 2);
    n = md::HorizonCullFilter(sr.granite_abs_cam_, out, n);
    if (front_to_back) {
        const float cx = sr.granite_abs_cam_[0], cz = sr.granite_abs_cam_[2];
        auto key = [cx, cz](const md::TerrainLodNode& p) { const float x = p.origin_x + 0.5f * p.size - cx, z = p.origin_z + 0.5f * p.size - cz; return x * x + z * z; };
        std::stable_sort(out, out + n, [&](const md::TerrainLodNode& a, const md::TerrainLodNode& b) { return key(a) < key(b); });
    }
    return n;
}

// R10: inputs and pipeline of the install's ground program (once; the biome list of the start position)
bool InstallReady(SDL_GPUDevice* dev, const MdCamera& abs_cam) {
    md::GroundLiveDriver& d = md::GroundLiveDriver::Get();
    SceneRender& sr = SceneRender::Get();
    SDL_GPUTextureSamplerBinding gsb[7]; sr.terrain.GetSharedGroundSamplers(gsb); d.SetMaps(gsb[0].texture, gsb[3].texture);
    const float cam[3] = { abs_cam.pos.x, abs_cam.pos.y, abs_cam.pos.z };
    float dir[3] = { abs_cam.target.x - abs_cam.pos.x, abs_cam.target.y - abs_cam.pos.y, abs_cam.target.z - abs_cam.pos.z };
    const float len = sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    for (float& x : dir) x /= len > 0.f ? len : 1.f;
    if (g.install_state == 0) {
        g.install_state = -1;
        bool ok = d.OnePassInputs(dev, cam[0], cam[2], cam, dir, g.gf, g.gg);
        if (ok && Rung() >= 11 && !md_onepass_install_light(g.gl)) { ok = false; fprintf(stderr, "[onepass] ERROR install light inputs not ready\n"); }
        for (int n = 1; n <= 4 && ok; ++n) {   // one variant per biome count, compiled up front (no stall inside the measured window)
            // the engine's table of run-time shaders has 8 places: with tiles only the tile programs are made (the bake programs are built by the pass itself)
            const char* spv = Tiles() ? d.Pass().OnePassShader(1, false, 1) : d.Pass().OnePassShader(n, Rung() >= 11);
            if (!spv) { ok = false; break; }
            GpuPipeline::Desc t;
            t.color_format = SceneFormat();
            t.layout.count = 0;
            t.raster.depth_test = true; t.raster.depth_write = true; t.raster.cull_back = false;
            t.has_depth_target = true;
            t.vert_uniform_bufs = 1; t.vert_samplers = 5;
            t.vert_path = "shaders/terrain_quadtree_batched_lod.vert"; t.frag_path = "onepass_install_ground"; t.frag_spv_path = spv;
            t.frag_uniform_bufs = 1; t.frag_samplers = Rung() >= 11 ? (FogVolume() ? md::GroundLivePass::kTileSamplers : md::GroundLivePass::kOnePassSamplers) : 12;
            GroundDepthState(t);
            if (Tiles()) {   // one draw program (the biomes are in the tile), one bake program per biome count
                const char* lspv = d.Pass().OnePassShader(n, Rung() >= 11);   // a node without a tile yet is drawn by the material program
                GpuPipeline::Desc lv = t;
                lv.frag_spv_path = lspv;
                ok = ok && lspv && g.install[n - 1].Create(lv);
                t.frag_path = "onepass_tile_ground"; t.frag_samplers = md::GroundLivePass::kTileSamplers; t.frag_uniform_bufs = 2;
                if (n == 1) ok = g.tile_draw[0].Create(t);
                if (n == 1) {   // key "merge": the same program taking the tile from the vertex stage
                    const char* mspv = d.Pass().OnePassShader(1, false, 16);
                    GpuPipeline::Desc m = t;
                    m.vert_path = "shaders/terrain_quadtree_batched_lod_tile.vert"; m.frag_path = "onepass_tile_merge"; m.frag_spv_path = mspv;
                    if (!mspv || !g.tile_merge.Create(m)) fprintf(stderr, "[onepass] ERROR merged tile pipeline\n");
                }
                if (CliffLive()) {
                    GpuPipeline::Desc c = t;
                    const char* cspv = d.Pass().OnePassShader(n, false, 3);
                    c.frag_path = "onepass_tile_cliff"; c.frag_spv_path = cspv;
                    ok = ok && cspv && g.tile_cliff[n - 1].Create(c);
                }
                const char* bspv = d.Pass().OnePassShader(n, false, 2);
                GpuPipeline::Desc b;
                b.layout.count = 0; b.raster.depth_test = false; b.raster.depth_write = false; b.raster.cull_back = false; b.has_depth_target = false;
                b.vert_uniform_bufs = 1; b.vert_samplers = 5; b.vert_path = "shaders/terrain_quadtree_batched_lod.vert"; b.frag_path = "onepass_tile_bake"; b.frag_spv_path = bspv;
                b.frag_uniform_bufs = 1; b.frag_samplers = 12; b.color_format = b.color_format2 = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
                ok = ok && bspv && g.tile_bake[n - 1].Create(b);
                if (CliffLive()) {
                    const char* nspv = d.Pass().OnePassShader(n, false, 4);
                    b.frag_path = "onepass_tile_bake_nocliff"; b.frag_spv_path = nspv;
                    ok = ok && nspv && g.tile_bake_nc[n - 1].Create(b);
                }
            }
            else ok = g.install[n - 1].Create(t);
        }
        if (ok && FogVolume()) {
            const char* fspv = d.Pass().OnePassShader(1, false, 5);
            GpuPipeline::Desc fv;
            fv.layout.count = 0; fv.raster.depth_test = false; fv.raster.depth_write = false; fv.raster.cull_back = false; fv.has_depth_target = false;
            fv.vert_path = "shaders/onepass_fs.vert"; fv.frag_path = "onepass_fogvol"; fv.frag_spv_path = fspv; fv.frag_uniform_bufs = 1; fv.color_format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
            SDL_GPUTextureCreateInfo ti{}; ti.type = SDL_GPU_TEXTURETYPE_2D; ti.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT; ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
            ti.width = md::GroundLivePass::kFogVolW; ti.height = md::GroundLivePass::kFogVolH; ti.layer_count_or_depth = 1; ti.num_levels = 1;
            g.fogvol_tex = SDL_CreateGPUTexture(dev, &ti);
            ok = fspv && g.fogvol_tex && g.fogvol.Create(fv);
            d.Pass().SetOnePassFogVolume(g.fogvol_tex);
        }
        if (ok) g.install_state = 1;
        fprintf(stderr, "[onepass] install ground program: %s, %d biomes, colour map %s\n", g.install_state == 1 ? "ready" : "ERROR FAILED", g.gg.biome_count, gsb[0].texture ? "yes" : "no");
    }
    if (g.install_state == 1) { memcpy(g.gf.cam_ws, cam, sizeof(g.gf.cam_ws)); memcpy(g.gf.cam_dir, dir, sizeof(g.gf.cam_dir)); }
    return g.install_state == 1;
}

// R10+: the nodes carry the biome-list slot of GroundLiveDriver::AssignSlots; they are ordered by slot (front to back kept inside one) and each run is one draw
void GroupNodes(SDL_GPUDevice* dev, md::TerrainLodNode* nodes, int n, const float cam[3]) {
    md::GroundLiveDriver& d = md::GroundLiveDriver::Get();
    d.AssignSlots(nodes, n, cam);
    std::stable_sort(nodes, nodes + n, [](const md::TerrainLodNode& a, const md::TerrainLodNode& b) { return a.list_slot < b.list_slot; });
    g.ngroups = 0; g.group_biomes_max = 0;
    for (int i = 0; i < n; ) {
        const int slot = nodes[i].list_slot;
        int j = i + 1;
        while (j < n && nodes[j].list_slot == slot) ++j;
        if (g.ngroups < 32) {
            static uint64_t frame = 0;
            if (g.ngroups == 0) ++frame;
            if (!d.OnePassSlotGroup(dev, slot, g.groups[g.ngroups], frame, &g.group_pending[g.ngroups])) g.groups[g.ngroups] = g.gg;   // no list (slot 0), missing or still loading arrays: the camera's list
            g.group_biomes_max = std::max(g.group_biomes_max, g.groups[g.ngroups].biome_count);
            g.group_slot[g.ngroups] = slot; g.group_count[g.ngroups] = j - i; ++g.ngroups;
        } else g.group_count[31] += j - i;
        i = j;
    }
}

// Key "merge": the live / steep nodes in their group order, then the nodes with a tile by class (the biggest tiles first: they are near) and near to far; the tile goes into the node data
// (the level field, read by the merged vertex program) and the nodes are uploaded again.
void OrderMerged(SDL_GPUDevice* dev, SDL_GPUCommandBuffer* cmd, md::TerrainLodNode* nodes, int count, const float cam[3]) {
    static md::TerrainLodNode src[md::TerrainLodTree::kMaxNodes];
    static NodeTile tile[md::TerrainLodTree::kMaxNodes];
    static uint8_t group[md::TerrainLodTree::kMaxNodes];
    static struct Item { uint64_t key; int from; } item[md::TerrainLodTree::kMaxNodes];
    int k = 0, first = 0;
    for (int i = 0; i < count; ++i) {
        while (k < g.ngroups - 1 && i >= first + g.group_count[k]) first += g.group_count[k++];
        src[i] = nodes[i]; tile[i] = g_node_tile[i]; group[i] = (uint8_t)k;
        const md::TerrainLodNode& n = nodes[i];
        const float dx = std::max({ n.origin_x - cam[0], cam[0] - (n.origin_x + n.size), 0.f }), dz = std::max({ n.origin_z - cam[2], cam[2] - (n.origin_z + n.size), 0.f });
        const bool group_ok = g.groups[k].biome_count >= 1 && g.groups[k].biome_count <= 4;
        const bool own = (tile[i].live || tile[i].cliff) && group_ok;
        item[i] = { own ? (uint64_t)i : ((uint64_t)(8 - tile[i].cls) << 32) + (uint64_t)(std::min(dx * dx + dz * dz, 4e9f)), i };   // own draws first (near), then big tiles (near) before small
    }
    std::sort(item, item + count, [](const Item& a, const Item& b) { return a.key < b.key || (a.key == b.key && a.from < b.from); });
    for (int i = 0; i < count; ++i) {
        const int f = item[i].from;
        nodes[i] = src[f]; g_node_tile[i] = tile[f]; g_node_group[i] = group[f];
        nodes[i].level = tile[f].layer * 4 + (tile[f].boosted == 2 ? 2 : 0) + (tile[f].coarse ? 1 : 0);
    }
    SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
    SceneRender::Get().terrain_quadtree_renderer_.UploadLodNodes(dev, cp, nodes, count, cam[0], cam[2]);
    SDL_EndGPUCopyPass(cp);
}

void DrawTerrain(SDL_GPURenderPass* rp, SDL_GPUCommandBuffer* cmd, const float* vp, const Vec3& eye, int count) {
    SceneRender& sr = SceneRender::Get();
    if (count <= 0) return;
    // the renderer binds its vertex samplers and uniforms; the pipeline is then replaced by this pass's one
    sr.terrain_quadtree_renderer_.BeginBatchedLod(rp, cmd, sr.terrain_granite_hmap, vp, eye.x, eye.y, eye.z);
    if (Prepass()) {
        SDL_BindGPUGraphicsPipeline(rp, g.prepass.SDLPipeline());
        sr.terrain_quadtree_renderer_.DrawBatchedLod(rp, cmd, count);
    }
    if (CountMode()) {
        SDL_BindGPUGraphicsPipeline(rp, g.count.SDLPipeline());
        sr.terrain_quadtree_renderer_.DrawBatchedLod(rp, cmd, count);
        return;
    }
    if (Rung() >= 10 && g.install_state == 1) {
        const LightSystem& ls = LightSystem::Get();
        float sun[4] = { -ls.sun_dir.x, -ls.sun_dir.y, -ls.sun_dir.z, 0.f }, col[4] = { ls.sun_color.x, ls.sun_color.y, ls.sun_color.z, 0.f }, amb[4] = { ls.ambient_color.x, ls.ambient_color.y, ls.ambient_color.z, 0.f };
        const bool lit = Rung() >= 11 && md_onepass_install_light(g.gl);
        if (lit) {
            for (int i = 0; i < 3; ++i) sun[i] = g.gl.sun_dir[i];
            for (int i = 0; i < 4; ++i) col[i] = g.gl.sun_colour[i];
            amb[0] = g.gl.env_w; amb[1] = g.gl.ambient_w; amb[2] = g.gl.world_extent;
        }
        md::GroundLivePass& pass = md::GroundLiveDriver::Get().Pass();
        { md::GroundLiveFogParams fp; InstallFog(fp); pass.SetOnePassFog(fp); }
        pass.SetOnePassWhite(Live().white);
        static int frame = 0;
        const bool report = ++frame % 100 == 0;
        int draws = 0;
        if (Tiles() && g_merged) {   // one instanced draw per tile class; live and steep nodes one each, by biome group
            g.gg1 = g.gg; g.gg1.biome_count = 1;
            const Uint32 idx = (Uint32)sr.terrain_quadtree_renderer_.LodTrianglesPerNode() * 3;
            // the first draw goes through the renderer: it binds the patch index buffer and draws node 0 alone
            auto own_group = [&](int i) { const int k = g_node_group[i]; const bool ok = g.groups[k].biome_count >= 1 && g.groups[k].biome_count <= 4; return ok && (g_node_tile[i].live || g_node_tile[i].cliff) ? k : -1; };
            int bound_prog = -1;
            bool index_bound = false;
            auto draw = [&](int at, int n) {
                if (!index_bound) { sr.terrain_quadtree_renderer_.DrawBatchedLod(rp, cmd, n); index_bound = true; }   // at == 0
                else SDL_DrawGPUIndexedPrimitives(rp, idx, (Uint32)n, 0, 0, (Uint32)at);
                ++draws;
            };
            for (int i = 0; i < count;) {
                const int k = own_group(i);
                if (k < 0) {
                    int j = i + 1;
                    while (j < count && own_group(j) < 0 && g_node_tile[j].cls == g_node_tile[i].cls) ++j;
                    const TileClass& t = g_tc[g_node_tile[i].cls];
                    SDL_BindGPUGraphicsPipeline(rp, g.tile_merge.SDLPipeline()); bound_prog = 0;
                    pass.OnePassBind(rp, cmd, g.gf, g.gg1, g.dw, g.dh, sun, col, amb, lit ? &g.gl : nullptr, t.albedo, t.normal, false);
                    draw(i, j - i);
                    i = j;
                    continue;
                }
                const bool live = g_node_tile[i].live;
                const int prog = live ? 101 + k : 1 + k;
                const TileClass& t = g_tc[g_node_tile[i].cls];
                if (live) {
                    if (prog != bound_prog) {
                        SDL_BindGPUGraphicsPipeline(rp, g.install[g.groups[k].biome_count - 1].SDLPipeline());
                        pass.OnePassBind(rp, cmd, g.gf, g.groups[k], g.dw, g.dh, sun, col, amb, lit ? &g.gl : nullptr);
                    }
                } else {
                    SDL_BindGPUGraphicsPipeline(rp, g.tile_cliff[g.groups[k].biome_count - 1].SDLPipeline());
                    pass.OnePassBind(rp, cmd, g.gf, g.groups[k], g.dw, g.dh, sun, col, amb, lit ? &g.gl : nullptr, t.albedo, t.normal, true);
                    const float u[4] = { g_nodes[i].origin_x, g_nodes[i].origin_z, g_nodes[i].size, (float)t.side };
                    pass.OnePassTile(cmd, u, g_node_tile[i].layer, (float)g_node_tile[i].boosted, g_node_tile[i].coarse ? 1.f : 0.f);
                }
                bound_prog = prog;
                draw(i, 1);
                ++i;
            }
        } else if (Tiles()) {   // one draw per node: its tile is a uniform
            int k = 0, first = 0, bound_cls = -1, bound_prog = -1;   // program: 0 = the tile alone, 1 + group = a steep node of that group
            g.gg1 = g.gg; g.gg1.biome_count = 1;
            const Uint32 idx = (Uint32)sr.terrain_quadtree_renderer_.LodTrianglesPerNode() * 3;
            for (int i = 0; i < count; ++i) {
                while (k < g.ngroups - 1 && i >= first + g.group_count[k]) first += g.group_count[k++];
                const TileClass& t = g_tc[g_node_tile[i].cls];
                const bool group_ok = g.groups[k].biome_count >= 1 && g.groups[k].biome_count <= 4;
                const bool live = g_node_tile[i].live && group_ok, cliff = !live && g_node_tile[i].cliff && group_ok;
                const int prog = live ? 101 + k : cliff ? 1 + k : 0;
                if (live) {
                    if (prog != bound_prog) {
                        SDL_BindGPUGraphicsPipeline(rp, g.install[g.groups[k].biome_count - 1].SDLPipeline());
                        pass.OnePassBind(rp, cmd, g.gf, g.groups[k], g.dw, g.dh, sun, col, amb, lit ? &g.gl : nullptr);
                        bound_prog = prog; bound_cls = -1;
                    }
                    if (i == 0) sr.terrain_quadtree_renderer_.DrawBatchedLod(rp, cmd, 1);
                    else SDL_DrawGPUIndexedPrimitives(rp, idx, 1, 0, 0, (Uint32)i);
                    continue;
                }
                if (prog != bound_prog || bound_cls != g_node_tile[i].cls) {   // without cliffs one program serves every node: the biomes are in the tile
                    const md::GroundLiveGroup& grp = cliff ? g.groups[k] : g.gg1;
                    if (prog != bound_prog) SDL_BindGPUGraphicsPipeline(rp, (cliff ? g.tile_cliff[grp.biome_count - 1] : g.tile_draw[0]).SDLPipeline());
                    pass.OnePassBind(rp, cmd, g.gf, grp, g.dw, g.dh, sun, col, amb, lit ? &g.gl : nullptr, t.albedo, t.normal, cliff);
                    bound_cls = g_node_tile[i].cls; bound_prog = prog;
                }
                const float tile[4] = { g_nodes[i].origin_x, g_nodes[i].origin_z, g_nodes[i].size, (float)t.side };
                static const bool one_tile = getenv("MD_ONEPASS_ONETILE") != nullptr;   // cost split: every node samples layer 0 of its class
                pass.OnePassTile(cmd, tile, one_tile ? 0 : g_node_tile[i].layer, (float)g_node_tile[i].boosted, g_node_tile[i].coarse ? 1.f : 0.f);
                if (i == 0) sr.terrain_quadtree_renderer_.DrawBatchedLod(rp, cmd, 1);
                else SDL_DrawGPUIndexedPrimitives(rp, idx, 1, 0, 0, (Uint32)i);
            }
            draws = count;
        }
        g_frame_draws = draws;
        if (Tiles()) {
            if (report) fprintf(stderr, "[onepass] ground draws: nodes %d draws %d merge %d\n", count, draws, g_merged ? 1 : 0);
            return;
        }
        int first = 0;
        for (int k = 0; k < g.ngroups; ++k) {
            SDL_BindGPUGraphicsPipeline(rp, g.install[g.groups[k].biome_count - 1].SDLPipeline());
            pass.OnePassBind(rp, cmd, g.gf, g.groups[k], g.dw, g.dh, sun, col, amb, lit ? &g.gl : nullptr);
            // DrawBatchedLod binds the patch index buffer and draws from instance 0 (the first run); the later runs are the same draw with their first instance
            if (k == 0) sr.terrain_quadtree_renderer_.DrawBatchedLod(rp, cmd, g.group_count[0]);
            else SDL_DrawGPUIndexedPrimitives(rp, sr.terrain_quadtree_renderer_.LodTrianglesPerNode() * 3, (Uint32)g.group_count[k], 0, 0, (Uint32)first);
            first += g.group_count[k];
        }
        return;
    }
    SDL_BindGPUGraphicsPipeline(rp, g.terrain.SDLPipeline());
    SDL_GPUTextureSamplerBinding s[3] = { { g.ground->diffuse.SDLTexture(), g.ground->diffuse.SDLSampler() },
                                          { g.ground->normal.SDLTexture(), g.ground->normal.SDLSampler() },
                                          { g.blend.SDLTexture(), g.blend.SDLSampler() } };
    SDL_BindGPUFragmentSamplers(rp, 0, s, 3);
    sr.terrain_quadtree_renderer_.DrawBatchedLod(rp, cmd, count);
}

// one line with what this run really uses; scripts/onepass_settings.py compares it between the arms of a table
void PrintSettings(int rung) {
    static const char* keys[][2] = { {"tilecaps", "MD_ONEPASS_TILECAPS"}, {"tiledens", "MD_ONEPASS_TILEDENS"}, {"budget", "MD_ONEPASS_BUDGET"}, {"owndef", "MD_ONEPASS_OWNDEF"}, {"fif", "MD_ONEPASS_FIF"},
        {"scale", "MD_ONEPASS_SCALE"} };
    static const char* shown[] = { "MD_ONEPASS_NEARLIVE", "MD_ONEPASS_AA", "MD_ONEPASS", "MD_ONEPASS_FULL", "MD_ONEPASS_RUNG", "MD_ONEPASS_TILES", "MD_ONEPASS_ALPHA", "MD_ONEPASS_GRASS", "MD_ONEPASS_GRASSVLIGHT", "MD_ONEPASS_LAYERS", "MD_ONEPASS_EXPO", "MD_ONEPASS_SKY", "MD_ONEPASS_ROCKS", "MD_ONEPASS_NPC", "MD_ONEPASS_WATER", "MD_ONEPASS_WFOG", "MD_ONEPASS_HUBLIGHT", "MD_ONEPASS_MERGE", "MD_ONEPASS_UI", "MD_ONEPASS_FEATURES" };
    const LiveSwitches& live = Live();
    std::string line = "[onepass] settings: rung=" + std::to_string(rung) + " layers=" + std::to_string(Layers()) + " tiles=" + std::to_string(Tiles()) + " cutouts=" + std::to_string(AlphaTest())
        + " grass=" + std::to_string(live.grass) + " grassvlight=" + std::to_string(live.vlight) + " nearlive=" + std::to_string((int)live.near_live) + " aa=" + (live.aa == 0 ? "-" : live.aa == 2 ? "fxaa" : "cmaa") + " expo=" + std::to_string(Expo()) + " sky=" + std::to_string(live.sky) + " rocks=" + std::to_string(live.rocks) + " npc=" + std::to_string(live.npc) + " water=" + std::to_string(live.water) + " wfog=" + std::to_string(live.wfog) + " hublight=" + std::to_string(live.hublight) + " hubvlight=" + std::to_string(live.hubvlight) + " merge=" + std::to_string(live.merge) + " ui=" + std::to_string(live.ui) + " features=" + std::to_string(live.features);
    for (const auto& k : keys) { const char* e = getenv(k[1]); line += std::string(" ") + k[0] + "=" + (e && e[0] ? e : "-"); }
    for (char** v = environ; *v; ++v) {   // every other one-pass variable that is set
        if (strncmp(*v, "MD_ONEPASS", 10) != 0) continue;
        const std::string name(*v, strcspn(*v, "="));
        bool known = false;
        for (const auto& k : keys) known |= name == k[1];
        for (const char* n : shown) known |= name == n;
        if (!known) line += std::string(" ") + *v;
    }
    fprintf(stderr, "%s\n", line.c_str());
}

}   // namespace

bool WaitSwapchain() {
    static const bool on = getenv("MD_WAIT_SWAPCHAIN") && getenv("MD_WAIT_SWAPCHAIN")[0] == '1';
    return on;
}

void CountAcquire(bool got) {
    static int drawn = 0, skipped = 0;
    if (got) ++drawn; else ++skipped;
    if ((drawn + skipped) % 100 == 0) fprintf(stderr, "[acq] drawn %d skipped %d\n", drawn, skipped);
}

bool Set(const char* key, float v) {
    LiveSwitches& s = Live();
    if (!strcmp(key, "nearlive")) s.near_live = v;
    else if (!strcmp(key, "grass")) s.grass = v != 0.f;
    else if (!strcmp(key, "grassvlight")) s.vlight = v != 0.f;
    else if (!strcmp(key, "aa") && v >= 0.f && v <= 2.f) s.aa = (int)v;
    else if (!strcmp(key, "expo")) {
        if (s.expo != (v != 0.f)) static_cast<md::OnepassExposure&>(g_expo) = md::OnepassExposure{};   // starts settled again
        s.expo = v != 0.f;
    }
    else if (!strcmp(key, "sky") && v >= 0.f && v <= 2.f) s.sky = (int)v;
    else if (!strcmp(key, "rocks") && v >= 0.f && v <= 1.f) s.rocks = (int)v;
    else if (!strcmp(key, "npc")) s.npc = v != 0.f;
    else if (!strcmp(key, "water")) s.water = v != 0.f;
    else if (!strcmp(key, "wfog")) s.wfog = v != 0.f;
    else if (!strcmp(key, "wfogtest")) s.wfog_test = v;
    else if (!strcmp(key, "hublight")) s.hublight = v != 0.f;
    else if (!strcmp(key, "merge")) s.merge = v != 0.f;
    else if (!strcmp(key, "ui")) s.ui = v != 0.f;
    else if (!strcmp(key, "features")) s.features = v != 0.f;
    else if (!strcmp(key, "hubvlight")) s.hubvlight = v != 0.f ? 1 : 0;
    else if (!strcmp(key, "white")) s.white = v;
    else if (!strcmp(key, "scale") && v >= 0.5f && v <= 1.f) s.scale = v;
    else return false;
    return true;
}

bool AdaptedLogLum(float& out) {
    if (!Expo() || g_expo.adapted <= 0.f) return false;
    out = std::log(g_expo.adapted);
    return true;
}
void ReportSettings() { PrintSettings(Rung()); }

bool Enabled() {
    static const bool on = [] { ApplyFullSet(); const char* e = getenv("MD_ONEPASS"); return e && e[0] == '1'; }();
    return on;
}

bool Grass() { static const bool v = Flag("MD_ONEPASS_GRASS"); return v; }

// DE-395: the chain's sky in the one pass, after everything opaque: panorama dome (exposed as the frame is), moons, clouds; the last two leave the alpha alone
void DrawInstallSky(SDL_GPURenderPass* rp, SDL_GPUCommandBuffer* cmd, const MdCamera& cam, float aspect) {
    md::GroundLiveFogParams fp{}; InstallFog(fp);   // the one exposure of the frame
    const float hours = LightSystem::Get().current_hours;
    const md::KsVec3 real = md::KenshiSkySettings().SunDirection(hours);
    const Mat4 view = cam.ViewMatrix(); const float* v = mat4_ptr(view);
    SkyUBO sky = {};
    sky.cam_right[0] = v[0]; sky.cam_right[1] = v[4]; sky.cam_right[2] = v[8];
    sky.cam_up[0]    = v[1]; sky.cam_up[1]    = v[5]; sky.cam_up[2]    = v[9];
    sky.cam_fwd[0]   =-v[2]; sky.cam_fwd[1]   =-v[6]; sky.cam_fwd[2]   =-v[10];
    sky.sun_dir[0] = real.x; sky.sun_dir[1] = real.y; sky.sun_dir[2] = real.z;
    sky.horizon_col[0] = fp.exposure;
    sky.horizon_col[1] = Live().sky == 1 ? 1.f : 0.f;
    sky.fov_tan = tanf(cam.fovy * 0.00872664f); sky.aspect = aspect;
    GpuPassView pv = GpuPassView::FromRaw(rp, cmd);
    pv.BindPipeline(&g.skydome);
    const SDL_GPUTextureSamplerBinding tb{ SkyPanorama::Get().Tex(), SkyPanorama::Get().Sampler() };
    pv.BindFragmentSamplers(0, &tb, 1);
    pv.PushFragmentUniforms(0, &sky, sizeof(sky));
    pv.Draw(3, 1, 0, 0);
    const float sun[3] = { real.x, real.y, real.z };
    SkyMoons::Draw(pv, cam, sun, hours, true, fp.exposure);
    const SceneRender& sr = SceneRender::Get();
    SkyClouds::SetCameraWorld((float)sr.zone_ox * CHUNK_SIZE + cam.pos.x - sr.tnoff_x, (float)sr.zone_oz * CHUNK_SIZE + cam.pos.z - sr.tnoff_z);
    SkyClouds::Draw(pv, cam, hours, true, fp.exposure);
    if (Live().wfog && fp.weather_colour[3] > 0.f) {   // the weather part of the fog reaches the sky too: the install curve at the far clip
        const float x = std::min(std::max(g.gf.far_clip * fp.weather_density, 0.f), 1.f);
        const float curve = x < 0.5f ? 2.f * x * x : -2.f * (x - 1.f) * (x - 1.f) + 1.f;
        const float k = fp.sky_colour_w * fp.exposure;
        const float c[4] = { fp.weather_colour[0] * k, fp.weather_colour[1] * k, fp.weather_colour[2] * k, curve * fp.weather_colour[3] };
        pv.BindPipeline(&g.wfog_sky);
        pv.PushFragmentUniforms(0, c, sizeof(c));
        pv.Draw(3, 1, 0, 0);
    }
}

// key "hublight": buildings and feature objects take the ground's light, fog volume and exposure; off: their own flat light. "hubvlight" (default): per vertex
// (onepass_grass_vlight.hlsl HUB_VS); 0: per pixel (ground_live_glue.hlsl GW_HUB), +2 ms in the town at scale 0.67
void HubLight(SDL_GPUDevice* dev, SDL_GPURenderPass* rp, SDL_GPUCommandBuffer* cmd, const float* vp) {
    md::GroundLivePass& pass = md::GroundLiveDriver::Get().Pass();
    const bool want = Live().hublight && !CountMode() && !Hdr() && Rung() >= 11 && g.install_state == 1 && md_onepass_install_light(g.gl);
    if (want && g.hub_lit_state == 0) {
        bool ok = true;
        for (int k = 0; k < 2 && ok; ++k) {
            const char* spv = pass.OnePassShader(1, true, 11 + k);
            GpuPipeline::Desc h = g.hub_desc;
            h.frag_path = k == 0 ? "onepass_hub_lit" : "onepass_hub_lit_cut"; h.frag_spv_path = spv; h.frag_samplers = md::GroundLivePass::kTileSamplers; h.frag_uniform_bufs = 1;
            ok = spv && (k == 0 ? g.hub_lit : g.hub_lit_cut).Create(h);
        }
        g.hub_lit_state = ok ? 1 : -1;
        if (!ok) fprintf(stderr, "[onepass] ERROR lit building pipelines\n");
    }
    if (want && Live().hubvlight && g.hub_vl_state == 0) {   // lit per vertex
        const char* vs = pass.OnePassShader(1, true, 13);
        bool ok = vs != nullptr;
        for (int k = 0; k < 2 && ok; ++k) {
            const char* spv = pass.OnePassShader(1, true, 14 + k);
            GpuPipeline::Desc h = g.hub_desc;
            h.vert_path = "onepass_hub_vl"; h.vert_spv_path = vs; h.vert_samplers = 4;
            h.frag_path = k == 0 ? "onepass_hub_vl_px" : "onepass_hub_vl_cut"; h.frag_spv_path = spv; h.frag_samplers = k == 0 ? 3 : 4; h.frag_uniform_bufs = 1;
            ok = spv && (k == 0 ? g.hub_vl : g.hub_vl_cut).Create(h);
            if (ok && k == 0) { h.raster.cull_back = true; ok = g.hub_vl_back.Create(h); }   // map features (the install culls their back faces)
        }
        g.hub_vl_state = ok ? 1 : -1;
        if (!ok) fprintf(stderr, "[onepass] ERROR per-vertex building pipelines\n");
    }
    if (want && Live().hubvlight && g.hub_vl_state == 1) {
        float sun[4], col[4], amb[4];
        for (int i = 0; i < 4; ++i) { sun[i] = i < 3 ? g.gl.sun_dir[i] : 0.f; col[i] = g.gl.sun_colour[i]; }
        amb[0] = g.gl.env_w; amb[1] = g.gl.ambient_w; amb[2] = g.gl.world_extent; amb[3] = 0.f;
        md::GroundLiveFogParams fp{}; InstallFog(fp); pass.SetOnePassFog(fp);
        pass.SetOnePassWhite(Live().white);
        const std::vector<uint8_t>* block = pass.OnePassHubVertex(g.gf, g.dw, g.dh, sun, col, amb, vp);
        if (block) {
            SDL_GPUTextureSamplerBinding tb[4];
            pass.OnePassNpcLight(tb, g.gf, g.gl);
            SDL_BindGPUVertexSamplers(rp, 0, tb, 4);
            pass.OnePassHubPixel(cmd, AlphaTest() ? 1.f : 0.f);
            HubSpike::SetOverride(&g.hub_vl, AlphaTest() ? &g.hub_vl_cut : nullptr, block->data(), (uint32_t)(block->size() - 16));
            return;
        }
    }
    const bool on = want && g.hub_lit_state == 1;
    HubSpike::SetOverride(on ? &g.hub_lit : &g.hub, AlphaTest() ? (on ? &g.hub_lit_cut : &g.hub_cut) : nullptr);
    if (!on) return;
    float sun[4], col[4], amb[4];
    for (int i = 0; i < 4; ++i) { sun[i] = i < 3 ? g.gl.sun_dir[i] : 0.f; col[i] = g.gl.sun_colour[i]; }
    amb[0] = g.gl.env_w; amb[1] = g.gl.ambient_w; amb[2] = g.gl.world_extent; amb[3] = 0.f;
    md::GroundLiveFogParams fp{}; InstallFog(fp); pass.SetOnePassFog(fp);
    const float alpha = AlphaTest() ? 1.f : 0.f, white[4] = { Live().white, 0.f, 0.f, 0.f };
    SDL_GPUTextureSamplerBinding tb[md::GroundLivePass::kTileSamplers];
    for (auto& t : tb) t = { g.gf.interior, g.linear };
    pass.OnePassNpcLight(tb + 12, g.gf, g.gl);
    SDL_BindGPUFragmentSamplers(rp, 3, tb + 3, md::GroundLivePass::kTileSamplers - 3);   // 0..2 (and 3 for cut-outs) are the draws' own
    for (int kind = 11; kind <= 12; ++kind) {
        pass.OnePassNpcUniforms(kind, g.gf, g.dw, g.dh, sun, col, amb);
        pass.OnePassNpcSet(kind, "md_alphaTest", &alpha, 1); pass.OnePassNpcSet(kind, "gw_white", white, 4);
    }
    pass.OnePassNpcPush(cmd, 11);   // both programs declare the same block
    static bool said = false;
    if (!said) { said = true; fprintf(stderr, "[onepass] hub light: exposure %.4f fog near %.0f far %.0f weather amount %.2f farClip %.0f\n", fp.exposure, fp.fog_near, fp.fog_far, fp.weather_colour[3], g.gf.far_clip); }
}

void DrawGrass(md::GpuDevice& dev, SDL_GPURenderPass* rp, SDL_GPUCommandBuffer* cmd, const float* vp, const float cam[3]) {
    if (!Grass() || !Live().grass || g.install_state != 1 || Rung() < 11 || !md::grasspass::Ready()) return;
    md::GroundLivePass& pass = md::GroundLiveDriver::Get().Pass();
    const bool vlight = Live().vlight;   // E3: light and fog of the blades per vertex
    static const bool both = [&] {   // both programs before the first frame, so a switch in a running game builds nothing
        const SDL_GPUTextureFormat format = Hdr() ? SceneFormat() : SDL_GetGPUSwapchainTextureFormat(dev.SDLDevice(), _wnd::ptr());
        const char* colour_spv = pass.OnePassShader(1, true, 6);   // also sets up the values of the per-pixel program
        const bool pixel = md::grasspass::InitOnePass(colour_spv, format, nullptr, 0);
        const char* vs = pass.OnePassShader(1, true, 7);
        const char* fs = pass.OnePassShader(1, true, 8);
        const bool vertex = vs && fs && md::grasspass::InitOnePass(fs, format, vs, 1);
        if (!pixel || !vertex) fprintf(stderr, "[onepass] ERROR grass programs: per pixel %d, per vertex %d\n", pixel, vertex);
        return pixel && vertex;
    }();
    if (!both) return;
    static const bool vs_only = getenv("MD_ONEPASS_GRASSVSONLY") != nullptr;
    md::grasspass::DrawOnePass(rp, cmd, vp, cam, 1.f / 60.f, [](SDL_GPURenderPass* r, SDL_GPUCommandBuffer* c, void* user) {
        float sun[4], col[4], amb[4];
        for (int i = 0; i < 4; ++i) { sun[i] = i < 3 ? g.gl.sun_dir[i] : 0.f; col[i] = g.gl.sun_colour[i]; }
        amb[0] = g.gl.env_w; amb[1] = g.gl.ambient_w; amb[2] = g.gl.world_extent; amb[3] = 0.f;
        md::GrassVsValues vv = { static_cast<const float*>(user), md::grasspass::Phase() };
        md::GroundLiveDriver::Get().Pass().OnePassGrassBind(r, c, g.gf, g.dw, g.dh, sun, col, amb, g.gl, Live().vlight ? &vv : nullptr);
    }, const_cast<float*>(vp), vs_only, vlight ? 1 : 0);
    const SDL_Rect all = { 0, 0, g.dw, g.dh };
    SDL_SetGPUScissor(rp, &all);
}

namespace {
void InitOnce(md::GpuDevice& dev, SDL_GPUCommandBuffer* cmd) {
    g.init = true;
    // two frames in flight here (coordinator 8251429316; the engine sets 1 for the chain): with one, CPU and GPU run in series. MD_ONEPASS_FIF=1 for comparison.
    SDL_SetGPUAllowedFramesInFlight(dev.SDLDevice(), getenv("MD_ONEPASS_FIF") ? (Uint32)atoi(getenv("MD_ONEPASS_FIF")) : 2u);
    InitPipelines(dev.SDLDevice());
    md::load::Step("onepass pipelines");
    InitNoise(dev.SDLDevice(), cmd);
    HubSpike::SetInstanced(true);
    HubSpike::SetOcclusion(false);
    HubSpike::SetOverride(&g.hub, AlphaTest() ? &g.hub_cut : nullptr);
    fprintf(stderr, "[onepass] on, rung %d, ground layers %d\n", Rung(), Layers());
    PrintSettings(Rung());
}
}  // namespace

void Prewarm(const MdCamera& cam) {
    md::GpuDevice& dev = md::GpuDevice::Get();
    if (!g.init) {
        SDL_GPUCommandBuffer* cmd = dev.AcquireCommandBuffer();
        if (!cmd) return;
        InitOnce(dev, cmd);
        dev.Submit(cmd);
    }
    const MdCamera abs_cam = SceneRender::Get().GraniteAbsCam(cam);
    if (!g.ground_tried) { LoadGround(abs_cam.pos.x, abs_cam.pos.z); md::load::Step("onepass ground"); }
    if (Rung() >= 10 && g.install_state == 0) { InstallReady(dev.SDLDevice(), abs_cam); md::load::Step("onepass ground program"); }
}

void RenderFrame(const MdCamera& cam, float aspect, const NpcHook* npcs, float now_s) {
    md::GpuDevice& dev = md::GpuDevice::Get();
    SceneRender& sr = SceneRender::Get();
    dev.BeginFrame();
    dev.AdvanceFrameSlot();
    const auto t0 = std::chrono::steady_clock::now();
    SDL_GPUCommandBuffer* cmd = dev.AcquireCommandBuffer();
    if (!cmd) return;
    const int rung = Rung();
    if (Expo() && !md::GroundLiveHdr::Get().Ready() && !md::GroundLiveHdr::Get().Init(dev.SDLDevice())) fprintf(stderr, "[onepass] ERROR exposure chain\n");
    if (Expo() && md::GroundLiveHdr::Get().Ready()) ExposureTake(dev.SDLDevice());   // before the fog volume: one exposure for the whole frame
    if (!g.init) InitOnce(dev, cmd);

    // MD_ONEPASS_CPULOG: render-thread milliseconds of this frame by step, one line a frame
    static const bool cpulog = getenv("MD_ONEPASS_CPULOG") != nullptr;
    g_frame_baked = 0; g_frame_texels = 0.0; g_frame_draws = 0;
    double mark_ms[9] = {}; auto mark_t = std::chrono::steady_clock::now();
    mark_ms[0] = std::chrono::duration<double, std::milli>(mark_t - t0).count();   // begin: fence of the frame slot, command buffer
    auto mark = [&](int i) { const auto now = std::chrono::steady_clock::now(); mark_ms[i] += std::chrono::duration<double, std::milli>(now - mark_t).count(); mark_t = now; };
    static double split_ms[4] = {};   // tiles, grass and objects, town buildings, NPC
    auto timed = [&](int i, auto&& fn) { const auto a = std::chrono::steady_clock::now(); fn(); split_ms[i] += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count(); };
    sr.UpdateGraniteTerrain(cmd, cam, aspect);
    const MdCamera abs_cam = sr.GraniteAbsCam(cam);
    const Mat4 vp = abs_cam.ViewProjMatrix(aspect);
    mark(1);
    timed(2, [&] { TownBuildings::Get().Tick(abs_cam.pos.x, abs_cam.pos.z); });
    if (Grass() || Live().rocks) {   // R15: the exe pager's blades (range 50 m, density 1); key "rocks": the medium objects of the same streamer (range 100 m)
        static bool on = false;
        if (!on) { on = true; TownFoliage::Get().SetGrassExe(true); TownFoliage::Get().SetEnabled(true, 100.f); TownFoliage::Get().SetGrass(true, 50.f, 1.f); }
        timed(1, [&] { TownFoliage::Get().Tick(abs_cam.pos.x, abs_cam.pos.z); md::grasspass::FlushUpload(cmd, true); });
    }
    md::nav::NavWorld::Get().Tick(abs_cam.pos.x, abs_cam.pos.z);   // once a frame, as the chain's CullAndPrepass does
    // NPC bodies and hair (key "npc"): bones and visible lists before any pass
    bool npc_on = npcs && Live().npc && !CountMode() && !Hdr() && rung >= 11 && g.install_state == 1 && md::npcskin::Ready()
        && md::npcskin::InitOnePass(md::GroundLiveDriver::Get().Pass(), SDL_GetGPUSwapchainTextureFormat(dev.SDLDevice(), _wnd::ptr()));
    if (npc_on) timed(3, [&] { npc_on = npcs->prepare(npcs->user, cmd); });
    mark(2);
    if (!g.ground_tried) { LoadGround(abs_cam.pos.x, abs_cam.pos.z); md::load::Step("onepass ground"); }
    if (rung >= 10) { const bool made = g.install_state == 0; InstallReady(dev.SDLDevice(), abs_cam); if (made) md::load::Step("onepass ground program"); }

    int nodes = 0;
    if (rung >= 2 && g.ground) {
        static md::TerrainLodNode lod[md::TerrainLodTree::kMaxNodes];
        nodes = SelectNodes(lod, md::TerrainLodTree::kMaxNodes, (float)window_get_height(), rung >= 3);
        if (nodes > 0 && getenv("MD_ONEPASS_TILESTAT") && g.frames % 100 == 0) {
            // DE-395 D1 sizing: what per-node ground tiles would hold. Side = node size / pixel footprint at the node's nearest point (1080 lines, 60 deg), next power of two, >= 32.
            double mtex = 0.0, mtex_cap[3] = {};
            int live[3] = {}, by[12] = {};
            for (int i = 0; i < nodes; ++i) {
                const float dx = std::max({ lod[i].origin_x - sr.granite_abs_cam_[0], sr.granite_abs_cam_[0] - (lod[i].origin_x + lod[i].size), 0.f });
                const float dz = std::max({ lod[i].origin_z - sr.granite_abs_cam_[2], sr.granite_abs_cam_[2] - (lod[i].origin_z + lod[i].size), 0.f });
                const float d = std::sqrt(dx * dx + dz * dz + 40.f * 40.f), want = lod[i].size / (d * 0.00107f);
                int side = 32; while (side < want && side < 16384) side *= 2;
                mtex += (double)side * side / 1e6;
                for (int c = 0; c < 3; ++c) { const int cap = 256 << c; const int u = side < cap ? side : cap; mtex_cap[c] += (double)u * u / 1e6; if (side > cap) ++live[c]; }
                int b = 0; while ((32 << b) < side && b < 11) ++b; ++by[b];
            }
            fprintf(stderr, "[onepass] tiles: nodes %d size %.0f..%.0f m, texels %.1f M uncapped; cap 256: %.1f M, %d nodes over; cap 512: %.1f M, %d over; cap 1024: %.1f M, %d over; sides 32..: %d %d %d %d %d %d %d %d %d %d\n",
                    nodes, lod[0].size, lod[nodes - 1].size, mtex, mtex_cap[0], live[0], mtex_cap[1], live[1], mtex_cap[2], live[2], by[0], by[1], by[2], by[3], by[4], by[5], by[6], by[7], by[8], by[9]);
        }
        if (nodes > 0) {
            static const bool one_group = getenv("MD_ONEPASS_ONEGROUP") != nullptr;   // comparison: every node with the camera's biome list
            if (rung >= 10 && g.install_state == 1) { if (!one_group) GroupNodes(dev.SDLDevice(), lod, nodes, sr.granite_abs_cam_); else { g.ngroups = 1; g.groups[0] = g.gg; g.group_count[0] = nodes; g.group_biomes_max = g.gg.biome_count; } }
            SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
            sr.terrain_quadtree_renderer_.UploadLodNodes(dev.SDLDevice(), cp, lod, nodes, sr.granite_abs_cam_[0], sr.granite_abs_cam_[2]);
            SDL_EndGPUCopyPass(cp);
            sr.terrain_quadtree_renderer_.BakeLodNormals(cmd, sr.terrain_granite_hmap);
            g_nodes = lod;
            mark(3);
            if (Tiles() && rung >= 11 && g.install_state == 1) timed(0, [&] { UpdateTiles(dev.SDLDevice(), cmd, lod, nodes, sr.granite_abs_cam_); });
            g_merged = Live().merge && Tiles() && rung >= 11 && g.install_state == 1 && !CountMode() && g.tile_merge.SDLPipeline() != nullptr;
            if (g_merged) timed(0, [&] { OrderMerged(dev.SDLDevice(), cmd, lod, nodes, sr.granite_abs_cam_); });
            mark(4);
            if (FogVolume() && g.fogvol_tex && g.install_state == 1) {   // F1: the fog volume of this view, before the scene pass
                md::GroundLiveFogParams fp; InstallFog(fp); md::GroundLiveDriver::Get().Pass().SetOnePassFog(fp);
                SDL_GPUColorTargetInfo ct{}; ct.texture = g.fogvol_tex; ct.load_op = SDL_GPU_LOADOP_DONT_CARE; ct.store_op = SDL_GPU_STOREOP_STORE; ct.cycle = true;
                if (SDL_GPURenderPass* frp = SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr)) {
                    SDL_BindGPUGraphicsPipeline(frp, g.fogvol.SDLPipeline());
                    float rays[3][4];
                    {   // the view rays at the corners of the full-screen triangle, from the camera's basis
                        const Vec3 fw = vec3_norm(abs_cam.has_dir ? abs_cam.dir : vec3_sub(abs_cam.target, abs_cam.pos));
                        const Vec3 rt = vec3_norm(vec3_cross(fw, abs_cam.up)); const Vec3 up = vec3_cross(rt, fw);
                        const float th = tanf(abs_cam.fovy * 0.5f * 3.14159265f / 180.f), asp = (float)g.dw / (float)g.dh;
                        const float cx[3] = { -1.f, 3.f, -1.f }, cy[3] = { -1.f, -1.f, 3.f };
                        for (int k = 0; k < 3; ++k) { rays[k][0] = fw.x + rt.x * cx[k] * th * asp + up.x * cy[k] * th; rays[k][1] = fw.y + rt.y * cx[k] * th * asp + up.y * cy[k] * th; rays[k][2] = fw.z + rt.z * cx[k] * th * asp + up.z * cy[k] * th; rays[k][3] = 0.f; }
                    }
                    md::GroundLiveDriver::Get().Pass().OnePassFogVolDraw(frp, cmd, g.gf, rays);
                    SDL_EndGPURenderPass(frp);
                }
            }
        }
    }

    // blocking: a frame that is counted is a drawn one
    uint32_t w = 0, h = 0;
    SDL_GPUTexture* sc = nullptr;
    mark(5);
    const auto wait0 = std::chrono::steady_clock::now();
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, _wnd::ptr(), &sc, &w, &h)) sc = nullptr;
    const double wait_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - wait0).count();
    mark(6);
    CountAcquire(sc != nullptr);
    if (!sc) { dev.SubmitFrame(cmd); return; }
    const float scale = Live().scale >= 0.5f && Live().scale < 1.f ? Live().scale : 1.f;
    const uint32_t sw = scale < 1.f ? (uint32_t)(w * scale + 0.5f) : w, sh = scale < 1.f ? (uint32_t)(h * scale + 0.5f) : h;
    // water (key "water"): the original's program reads a map of the opaque depth, so a frame with water in view has a second pass
    const bool water_on = Live().water && !CountMode() && !Hdr() && rung >= 11 && md_onepass_water_in_view(cam, aspect);
    static bool depth_read = false;   // the depth texture can be sampled (key "water"): the usage is fixed at creation
    if ((int)sw != g.dw || (int)sh != g.dh || (scale < 1.f || AntiAlias() || Expo()) != (g.color != nullptr) || depth_read != (Cover() || Live().water)) {
        depth_read = Cover() || Live().water;
        if (g.depth) SDL_ReleaseGPUTexture(dev.SDLDevice(), g.depth);
        SDL_GPUTextureCreateInfo di{};
        di.type = SDL_GPU_TEXTURETYPE_2D; di.format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT; di.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | (depth_read ? SDL_GPU_TEXTUREUSAGE_SAMPLER : 0);
        di.width = sw; di.height = sh; di.layer_count_or_depth = 1; di.num_levels = 1;
        g.depth = SDL_CreateGPUTexture(dev.SDLDevice(), &di);
        if (g.color) SDL_ReleaseGPUTexture(dev.SDLDevice(), g.color);
        g.color = nullptr;
        if (g.small_aa) SDL_ReleaseGPUTexture(dev.SDLDevice(), g.small_aa);
        g.small_aa = nullptr;
        if (scale < 1.f || AntiAlias() || Expo()) {
            di.format = SDL_GetGPUSwapchainTextureFormat(dev.SDLDevice(), _wnd::ptr()); di.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
            g.color = SDL_CreateGPUTexture(dev.SDLDevice(), &di);
            if (scale < 1.f) g.small_aa = SDL_CreateGPUTexture(dev.SDLDevice(), &di);
        }
        if (g.hdr) SDL_ReleaseGPUTexture(dev.SDLDevice(), g.hdr);
        g.hdr = nullptr;
        if (Hdr() && md::GroundLiveHdr::Get().Init(dev.SDLDevice())) {
            di.format = SceneFormat(); di.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
            g.hdr = SDL_CreateGPUTexture(dev.SDLDevice(), &di);
        }
        if (Hdr() && !g.hdr) fprintf(stderr, "[onepass] ERROR exposure chain or target\n");
        g.dw = (int)sw; g.dh = (int)sh;
        fprintf(stderr, "[onepass] target %ux%u (swapchain %ux%u)\n", sw, sh, w, h);
    }

    const bool sky_on = Live().sky > 0 && !Hdr() && !CountMode() && rung >= 8;
    if (sky_on) {   // the panorama is its own render pass: before the scene pass
        const md::KenshiSkySettings ks; const float hours = LightSystem::Get().current_hours;
        const md::KsVec3 real = ks.SunDirection(hours), zen = ks.ZenithLight(hours); const auto ml = ks.GetMainLight(hours);
        const float s3[3] = { real.x, real.y, real.z }, z3[3] = { zen.x, zen.y, zen.z }, c3[3] = { ml.colour.x, ml.colour.y, ml.colour.z };
        SkyPanorama::Get().Update(cmd, s3, z3, c3);
    }
    SDL_GPUColorTargetInfo ct{};
    ct.texture = g.color ? g.color : sc; ct.load_op = SDL_GPU_LOADOP_CLEAR; ct.store_op = SDL_GPU_STOREOP_STORE;
    ct.clear_color = { 0.38f, 0.50f, 0.68f, 1.f };
    if (CountMode()) ct.clear_color = { 0.f, 0.f, 0.f, 1.f };
    if (Expo()) ct.clear_color.a = 0.f;   // the sky colour is the clear colour: shown, not measured
    if (g.hdr) { ct.texture = g.hdr; ct.clear_color = { 0.f, 0.f, 0.f, 0.f }; }   // alpha 0: nothing drawn, the composite leaves the sky colour
    SDL_GPUDepthStencilTargetInfo dt{};
    dt.texture = g.depth; dt.clear_depth = 1.f; dt.load_op = SDL_GPU_LOADOP_CLEAR; dt.store_op = Cover() || water_on ? SDL_GPU_STOREOP_STORE : SDL_GPU_STOREOP_DONT_CARE;
    dt.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE; dt.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    SDL_GPURenderPass* rp = SDL_BeginGPURenderPass(cmd, &ct, 1, &dt);

    const LightSystem& ls = LightSystem::Get();
    const FragU u = { { -ls.sun_dir.x, -ls.sun_dir.y, -ls.sun_dir.z, (float)rung },
                      { ls.sun_color.x, ls.sun_color.y, ls.sun_color.z, AlphaTest() ? 1.f : 0.f },
                      { ls.ambient_color.x, ls.ambient_color.y, ls.ambient_color.z, 0.f },
                      { abs_cam.pos.x, abs_cam.pos.y, abs_cam.pos.z, 0.f },
                      { g.tile[0], g.tile[1], g.tile[2], g.tile[3] },
                      { g.slope_tile[0], g.slope_tile[1], (float)Layers(), 0.f } };
    SDL_PushGPUFragmentUniformData(cmd, 0, &u, sizeof(u));

    if (rung == 1) {
        SDL_BindGPUGraphicsPipeline(rp, g.copy.SDLPipeline());
        SDL_GPUTextureSamplerBinding s{ g.noise, g.nearest };
        SDL_BindGPUFragmentSamplers(rp, 0, &s, 1);
        SDL_DrawGPUPrimitives(rp, 3, 1, 0, 0);
    } else if (rung >= 2) {
        const float sun[8] = {};
        auto buildings = [&]() {
            if (CountMode()) return;
            const int rocks = Live().rocks;
            HubSpike::SetTerrainInGbuf(true);   // TERRAIN-mode rocks have no ground program here yet (docs/FAILED_APPROACHES.md): not drawn
            HubLight(dev.SDLDevice(), rp, cmd, mat4_ptr(vp));
            timed(2, [&] { TownBuildings::Get().Draw(rp, cmd, mat4_ptr(vp), sun, abs_cam.pos.x, abs_cam.pos.z, sr.terrain_frustum_planes_); });
            g.feat_n = 0; g.feat_tris = 0;
            if (Live().features) timed(2, [&] {   // map features with their own textures (features.dat), with the building program in use (per vertex; key hublight 0: their own flat light); 300 m, as the chain
                const void* vs = nullptr; uint32_t vs_size = 0; GpuPipeline* cut = nullptr; GpuPipeline* p = HubSpike::Override(vs, vs_size, &cut);
                if (p) g.feat_n = FeatureScatterSystem::Get().DrawInstanced(rp, cmd, p == &g.hub_vl ? g.hub_vl_back : p == &g.hub ? g.hub_back : *p, *p, cut, vs, vs_size, mat4_ptr(vp), abs_cam.pos.x, abs_cam.pos.z, 300.0f, sr.terrain_frustum_planes_, &g.feat_tris);
            });
            if (rocks) timed(2, [&] { TownFoliage::Get().Draw(rp, cmd, mat4_ptr(vp), sun, abs_cam.pos.x, abs_cam.pos.z, sr.terrain_frustum_planes_); });
        };
        if (rung >= 3) buildings();
        static const bool grass_first = !getenv("MD_ONEPASS_GRASSLAST");   // blades before the ground, which early depth then skips under them (MD_ONEPASS_GRASSLAST: the other order)
        const float gcam[3] = { abs_cam.pos.x, abs_cam.pos.y, abs_cam.pos.z };
        if (npc_on && md_onepass_install_light(g.gl)) {   // before the ground, which early depth then skips under them
            md::npcskin::Frame nf;
            const Mat4 lvp = cam.ViewProjMatrix(aspect);   // the NPC positions are in the local camera's space
            nf.cmd = cmd; nf.w = g.dw; nf.h = g.dh; nf.view_proj = mat4_ptr(lvp); cam.CamPosToArr(nf.cam);
            const auto npc_t0 = std::chrono::steady_clock::now();
            npcs->fill(npcs->user, nf);
            md::npcskin::OnePass o{ &md::GroundLiveDriver::Get().Pass(), &g.gf, &g.gl, { g.gl.sun_dir[0], g.gl.sun_dir[1], g.gl.sun_dir[2], 0.f },
                { g.gl.sun_colour[0], g.gl.sun_colour[1], g.gl.sun_colour[2], g.gl.sun_colour[3] }, { g.gl.env_w, g.gl.ambient_w, g.gl.world_extent, 0.f },
                { abs_cam.pos.x - cam.pos.x, abs_cam.pos.y - cam.pos.y, abs_cam.pos.z - cam.pos.z } };
            md::npcskin::DrawOnePass(rp, nf, o);
            split_ms[3] += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - npc_t0).count();
        }
        if (grass_first) timed(1, [&] { DrawGrass(dev, rp, cmd, mat4_ptr(vp), gcam); });
        DrawTerrain(rp, cmd, mat4_ptr(vp), abs_cam.pos, nodes);
        if (!grass_first) timed(1, [&] { DrawGrass(dev, rp, cmd, mat4_ptr(vp), gcam); });
        if (rung >= 10) SDL_PushGPUFragmentUniformData(cmd, 0, &u, sizeof(u));
        if (rung == 2) buildings();
        if (sky_on && SkyPanorama::Get().Ready()) DrawInstallSky(rp, cmd, cam, aspect);
        else if (rung >= 8 && !CountMode() && !g.hdr && !Expo()) {
            SDL_BindGPUGraphicsPipeline(rp, g.sky.SDLPipeline());
            SDL_DrawGPUPrimitives(rp, 3, 1, 0, 0);
        }
    }
    SDL_EndGPURenderPass(rp);
    if (water_on) {
        md_onepass_water_depth(cmd, g.depth, g.dw, g.dh, cam, aspect);
        SDL_GPUColorTargetInfo wct = ct; wct.load_op = SDL_GPU_LOADOP_LOAD; wct.cycle = false;
        SDL_GPUDepthStencilTargetInfo wdt = dt; wdt.load_op = SDL_GPU_LOADOP_LOAD; wdt.store_op = Cover() ? SDL_GPU_STOREOP_STORE : SDL_GPU_STOREOP_DONT_CARE; wdt.cycle = false;
        if (SDL_GPURenderPass* wp = SDL_BeginGPURenderPass(cmd, &wct, 1, &wdt)) {
            md::GroundLiveFogParams wfp{}; InstallFog(wfp);   // the one exposure of the frame
            md_onepass_water_draw(wp, cmd, cam, aspect, now_s, wfp.exposure);
            SDL_EndGPURenderPass(wp);
        }
    }
    if (g.hdr) {
        md::GroundLiveHdrParams hp; float frame_dt = 0.f;
        md_onepass_hdr_params(hp, frame_dt);
        md::GroundLiveHdr::Get().Run(cmd, g.hdr, g.dw, g.dh, frame_dt, hp);
        SDL_GPUColorTargetInfo ot{}; ot.texture = g.color ? g.color : sc; ot.load_op = SDL_GPU_LOADOP_CLEAR; ot.store_op = SDL_GPU_STOREOP_STORE;
        ot.clear_color = { 0.38f, 0.50f, 0.68f, 1.f };
        if (SDL_GPURenderPass* op = SDL_BeginGPURenderPass(cmd, &ot, 1, nullptr)) {
            md::GroundLiveHdr::Get().Composite(op, cmd, SDL_GetGPUSwapchainTextureFormat(dev.SDLDevice(), _wnd::ptr()), SDL_GPU_TEXTUREFORMAT_INVALID);
            SDL_EndGPURenderPass(op);
        }
    }
    bool resolved = false;
    // key "ui": interface over the finished frame. It goes at the end of the FXAA pass when that one writes the swapchain, else into a pass of its own.
    const bool ui = sc && Live().ui && npcs && npcs->ui_draw;
    bool ui_done = false;
    if (ui) npcs->ui_prepare(npcs->user, cmd);
    if (g.color && Fxaa() && scale >= 1.f && sc && g.linear) {
        SDL_GPUColorTargetInfo at{}; at.texture = sc; at.load_op = SDL_GPU_LOADOP_DONT_CARE; at.store_op = SDL_GPU_STOREOP_STORE;
        if (SDL_GPURenderPass* ap = SDL_BeginGPURenderPass(cmd, &at, 1, nullptr)) {
            SDL_BindGPUGraphicsPipeline(ap, g.fxaa.SDLPipeline());
            const SDL_GPUTextureSamplerBinding tb{ g.color, g.linear };
            SDL_BindGPUFragmentSamplers(ap, 0, &tb, 1);
            SDL_DrawGPUPrimitives(ap, 3, 1, 0, 0);
            if (ui) { npcs->ui_draw(npcs->user, cmd, ap); ui_done = true; }
            SDL_EndGPURenderPass(ap);
            resolved = true;
        }
    } else if (g.color && AntiAlias() && !Fxaa() && scale >= 1.f && sc) {   // R16: the chain's CMAA 2 on the single target
        static Cmaa2Pass cmaa;
        static const bool ok = cmaa.Init();
        resolved = ok && cmaa.Apply(cmd, g.color, g.dw, g.dh, sc);
    }
    SDL_GPUTexture* upscale_from = g.color;
    if (g.color && g.small_aa && Fxaa() && sc && g.linear) {   // scale < 1: anti-alias the small picture, then stretch it
        SDL_GPUColorTargetInfo at{}; at.texture = g.small_aa; at.load_op = SDL_GPU_LOADOP_DONT_CARE; at.store_op = SDL_GPU_STOREOP_STORE; at.cycle = true;
        if (SDL_GPURenderPass* ap = SDL_BeginGPURenderPass(cmd, &at, 1, nullptr)) {
            SDL_BindGPUGraphicsPipeline(ap, g.fxaa.SDLPipeline());
            const SDL_GPUTextureSamplerBinding tb{ g.color, g.linear };
            SDL_BindGPUFragmentSamplers(ap, 0, &tb, 1);
            SDL_DrawGPUPrimitives(ap, 3, 1, 0, 0);
            SDL_EndGPURenderPass(ap);
            upscale_from = g.small_aa;
        }
    }
    if (g.color && !resolved) {
        SDL_GPUBlitInfo bi{};
        bi.source.texture = upscale_from; bi.source.w = (Uint32)g.dw; bi.source.h = (Uint32)g.dh;
        bi.destination.texture = sc; bi.destination.w = w; bi.destination.h = h;
        bi.load_op = SDL_GPU_LOADOP_DONT_CARE; bi.filter = SDL_GPU_FILTER_LINEAR;
        SDL_BlitGPUTexture(cmd, &bi);
    }
    if (ui && !ui_done) {
        SDL_GPUColorTargetInfo ut{}; ut.texture = sc; ut.load_op = SDL_GPU_LOADOP_LOAD; ut.store_op = SDL_GPU_STOREOP_STORE;
        if (SDL_GPURenderPass* up = SDL_BeginGPURenderPass(cmd, &ut, 1, nullptr)) {
            npcs->ui_draw(npcs->user, cmd, up);
            SDL_EndGPURenderPass(up);
        }
    }

    g.cpu_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() - wait_ms;
    if (++g.frames % 100 == 0) {
        const TownBuildings::Stats& ts = TownBuildings::Get().stats();
        fprintf(stderr, "[onepass] rung %d layers %d cpu_ms %.2f nodes %d building draws %d tris %lld ground groups %d biomes max %d features %d tris %lld\n", rung, Layers(), g.cpu_ms / 100.0, nodes, ts.draws, (long long)ts.triangles, g.ngroups, g.group_biomes_max, g.feat_n, g.feat_tris);
        fprintf(stderr, "[onepass] cpu split: tiles %.2f grass %.2f town %.2f npc %.2f rest %.2f\n", split_ms[0] / 100.0, split_ms[1] / 100.0, split_ms[2] / 100.0, split_ms[3] / 100.0,
                (g.cpu_ms - split_ms[0] - split_ms[1] - split_ms[2] - split_ms[3]) / 100.0);
        for (double& v : split_ms) v = 0.0;
        g.cpu_ms = 0.0;
    }

    if (md::load::g_loading) {   // the loading picture is the frame's only window output until the world is whole
        int left = 0;
        for (int i = 0; i < nodes; ++i) left += g_node_tile[i].live;
        // a few nodes keep the material program for good, so "every tile in view" is: the bake has had nothing to do for 20 frames
        static int idle = 0;
        idle = g_frame_baked == 0 && !g_job.active ? idle + 1 : 0;
        md::load::g_world_ready = g.install_state != 0 && nodes > 0 && (g.install_state != 1 || left == 0 || idle >= 20) && (!sky_on || SkyPanorama::Get().Ready()) && !TownBuildings::Get().Pending();
        if (nodes > 0 && g.install_state == 1) md::load::Part("tiles", nodes - left, nodes);
        md::load::Cover(cmd, sc, w, h);
    }
#ifdef MONKEY_DUST_EDITOR
    char path[256];
    if (EditorScreenshot_ConsumePending(path, sizeof(path))) {
        EditorScreenshot_CaptureAndSubmit(dev.SDLDevice(), cmd, sc, w, h, SDL_GetGPUSwapchainTextureFormat(dev.SDLDevice(), _wnd::ptr()), path);
        if (Cover()) PrintCover(dev.SDLDevice());
        return;
    }
#endif
    mark(7);
    dev.SubmitFrame(cmd);
    if (Expo() && g.color) ExposureMeasure(dev.SDLDevice(), g.color, g.dw, g.dh);
    SDL_WaitForGPUSwapchain(dev.SDLDevice(), _wnd::ptr());   // the pacing wait comes before the next frame's input is read
    mark(8);
    static auto last_start = t0;
    const double frame_ms = std::chrono::duration<double, std::milli>(t0 - last_start).count();   // start to start: the frame before this one
    last_start = t0;
    if (cpulog) fprintf(stderr, "[cpu] begin %.2f terrain %.2f stream %.2f nodes %.2f tiles %.2f rest %.2f swapchain %.2f record %.2f submit %.2f merge %d frame %.2f baked %d texels %.3f draws %d grass %.2f\n", mark_ms[0], mark_ms[1], mark_ms[2], mark_ms[3], mark_ms[4], mark_ms[5], mark_ms[6], mark_ms[7], mark_ms[8], g_merged ? 1 : 0, frame_ms, g_frame_baked, g_frame_texels / 1e6, g_frame_draws, md::grasspass::TakeUploadMs());
}

}   // namespace onepass
