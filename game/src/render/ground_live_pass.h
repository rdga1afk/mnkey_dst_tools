#pragma once
// Ground live pass (path 1, ground design A): the ORIGINAL terrain vertex + fragment programs of the player's install run per pixel on our packed terrain G-buffer and write the
// original's three G-buffer targets (buf0 albedo in YCoCg checkerboard, buf1 world normal, buf2 distance / farClip). Compiled at run time from KENSHI_DIR
// (game/src/render/ground_live_glue.hlsl wraps the original files). One draw per biome list (1..4 biomes); the caller supplies the per-biome layer arrays. Default off.
#include <monkey_dust/world/ground_pack.h>
#include <SDL3/SDL_gpu.h>
#include <monkey_dust/render/size_slots.h>
#include <string>
#include <vector>

namespace md {

struct GroundLiveBiome {
    GroundPack pack;
    SDL_GPUTexture* diffuse = nullptr;   // 2D array, layers: base, slope, cliff, grass, dirt, road
    SDL_GPUTexture* normal = nullptr;
};

struct GroundLiveGroup {                  // the pixels of one biome list
    int slot = 1;                         // value of this group in the slot target (1..31)
    int biome_count = 1;                  // 1..4, main biome first
    bool no_tint = false;                 // the colour / overlay maps of the tile are not enabled: white.dds / nothing.dds (ZoneMapOverlay::enable)
    bool layer_bias = false;              // B2: the layers of this far class are sampled with a positive lod bias (the old path's layer LOD at distance)
    int cls = 0;                          // NOW-0 B variants: 1 / 2 = far classes (colour map two / three mips coarser, layer lod bias); 0 = as the install program runs
    bool far = false;                     // no layer set resident yet: drawn with the original far program (distant.png) instead of being skipped
    SDL_GPUTexture* blend_map = nullptr;  // the blend map with the channels of this list's entries (see GroundLiveDriver::BlendFor); null = f.blend_map
    GroundLiveBiome biome[4];
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;   // scissor (pixels); x1 <= x0 = the whole target
};

struct GroundLiveFrame {
    SDL_GPUTexture* depth = nullptr;      // terrain G-buffer depth (float, ndc z), sampled with Load
    SDL_GPUTexture* packed = nullptr;     // R16G16B16A16_UINT, terrain_gbuf_pack.glsl
    SDL_GPUTexture* blend_map = nullptr;  // read with >= 2 biomes
    SDL_GPUTexture* overlay = nullptr;
    SDL_GPUTexture* colour = nullptr;
    SDL_GPUTexture* colour_l3 = nullptr, *colour_l4 = nullptr;   // the colour map from its mip 3 / 4 (NOW-0 B1)
    SDL_GPUTexture* white = nullptr;      // white.dds stand-in (colour map of a tile that is not enabled)
    SDL_GPUTexture* black = nullptr;      // nothing.dds stand-in (overlay map of a tile that is not enabled)
    SDL_GPUTexture* interior = nullptr;   // "no interior" 1x1
    SDL_GPUTexture* distant = nullptr;    // data/newland/land/overlaymaps/distant.png (the far program's distantColour)
    float inv_vp[16] = {};                // gw_invVP in column-major memory order (glm layout)
    float cam_ws[3] = {};                 // camera position in metres, world corner origin
    float inv_pr[16] = {};                // the inverse of projection * rotation (camera at the origin), column-major: a clip position maps to a camera-relative world position, no 1e4 m translation in the matrix
    float cam_dir[3] = { 0.f, 0.f, 1.f };    // unit view direction
    float far_clip = 40000.f,   // units (0.1 m)
    wetness = 0.f, water_height_rel = -1.0e8f;
    float biome_rect[4] = { -147456.f, -147456.f, 147456.f, 147456.f }, overlay_rect[4] = { -147456.f, -147456.f, 147456.f, 147456.f };
    SDL_GPUTexture* slot_tex = nullptr;   // R8_UINT, the biome-list slot of each pixel (second target of the terrain G-buffer pass; 0 = none)
};

// The inputs of the original main_fs that come from the weather / engine (docs/research/MAIN_LIGHT_INPUTS_2026-11-10.md).
struct GroundLiveCacheView {               // the baked rings for the fetch draw (MD_GROUND_CACHE); null textures = no fetch
    SDL_GPUTexture* a[3] = {}; SDL_GPUTexture* b[3] = {};
    float rect[3][4] = {};                // baked rectangle of each ring, metres (x0, z0, x1, z1)
    float d_min = 150.f;                  // D: nearer pixels keep the program
    float min_ny = 0.7f;                  // steeper pixels keep the program
};

struct GroundLiveLightParams {
    float sun_dir[3] = { 0.f, 1.f, 0.f }, sun_colour[4] = { 1.f, 1.f, 1.f, 1.f }, env_w = 1.f, ambient_w = 1.f;   // sunDirection, sunColour (w = strength), envColour.w, ambientParams.w
    float world_origin_xz[2] = { 0.f, 0.f }, world_extent = 294912.f;   // camera position (Kenshi units, centred on the world centre) and the extent of the ambient map: exe sets worldSize = (1/(147456 - -147456), same, 0.5 + size * camera.x, 0.5 + size * camera.z)
    SDL_GPUTexture* ambient_map = nullptr; SDL_GPUSampler* ambient_smp = nullptr;
    SDL_GPUTexture* irr_cube = nullptr; SDL_GPUSampler* irr_smp = nullptr;
    SDL_GPUTexture* spec_cube = nullptr; SDL_GPUSampler* spec_smp = nullptr;
};

// The release consumer (no translated resolve, docs/research/GROUND_BASE_PATH1_DESIGN_2026-11-12.md): the original fog quad (post/fog.hlsl atmosphere_fog_fs) over Lit(), then the
// fixed exposure of the exe (0.55 / lerp(MIN, MAX, saturate(5 sun.y)), UpdateKLight), written into the ground target of the ground pass. Values in Kenshi units (0.1 m), as the KLight UBO holds them.
struct GroundLiveFogParams {
    float sun_real[3] = { 0.f, 1.f, 0.f };          // sunDirectionReal
    float fog_near = 0.f, fog_far = 0.f;            // pFogParams.y / .z
    float horizon[4] = { 0.f, 0.f, 0.f, 0.f };      // horizonClouds
    float exposure = 1.f;
    float weather_colour[4] = { 0.f, 0.f, 0.f, 0.f }, weather_density = 0.f, sky_colour_w = 0.f;   // fogColour (a = amount), fogDensity, sunColour.w (one pass)
};
struct GrassVsValues { const float* view_proj; float time; };   // E3: what the blade vertex program needs besides the light

class GroundLivePass {
public:
    bool Init(SDL_GPUDevice* dev, const std::string& kenshi_dir);   // false + log when the original files do not compile
    void Shutdown();
    bool Ready() const { return ready_; }
    bool EnsureTargets(int w, int h);                                // RGBA8, RGBA8, R32F
    SDL_GPUTexture* Albedo() const { return t_[0]; }
    SDL_GPUTexture* Normal() const { return t_[1]; }
    SDL_GPUTexture* Dist() const { return t_[2]; }
    SDL_GPUTexture* Raw(int i) const { return (i >= 0 && i < 3) ? t_[i] : nullptr; }   // the 3 raw G-buffer targets (RGBA8, RGBA8, R32F distance); the A2 check reads t_[2]
    SDL_GPUTexture* AuxB() const { return aux_; }   // Decode(): the world normal as stored (rgb, 0..1) + the distance (a, 0 = not written), RGBA16F
    SDL_GPUTexture* AlbedoRgb() const { return rgb_; }   // Decode(): decodePixel of the albedo target + gloss in alpha, RGBA16F
    bool Decode(SDL_GPUCommandBuffer* cmd);                // after Run()
    bool DecodeTo(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* const src[3], int w, int h, SDL_GPUTexture* out_rgb, SDL_GPUTexture* out_aux);   // the same decode over other targets (the cache bake)
    // Live-ground cache (MD_GROUND_CACHE): the program over a strip of ring texels into dst (RGBA8, RGBA8, R32F, w x h); one draw per cell (scissor x0..y1 in dst pixels),
    // the surface from the world heightmap (GW_BAKE in ground_live_glue.hlsl: bake0 origin, bake1 height range / extent / resolution, bake2 axes)
    bool Bake(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* const dst[3], int w, int h, const GroundLiveFrame& f, SDL_GPUTexture* hmap, const float bake0[4], const float bake1[4], const float bake2[4],
              const GroundLiveGroup* cells, int n);
    bool BakeReady() const { return bake_ok_; }
    void SetCacheView(const GroundLiveCacheView* v) { cache_view_ = v; }   // the next Run() serves the rings (null: off)
    // After Run(): the ORIGINAL main_fs (deferred.hlsl, no shadow) over the three raw targets; Lit() = rgb light (HDR, before fog / exposure), alpha 1 where the pass wrote a pixel (0 = clipped / not written).
    bool Light(SDL_GPUCommandBuffer* cmd, const GroundLiveFrame& f, const GroundLiveLightParams& p);
    // After Light(): paints Lit() from the colour code the terrain geometry stored above the slot bits (md.set_debug_view 1..4, see ground_live_debug.hlsl).
    bool DebugView(SDL_GPUCommandBuffer* cmd, const GroundLiveFrame& f, SDL_GPUTexture* target);
    SDL_GPUTexture* Lit() const { return lit_; }
    bool LightReady() const { return light_.pipe != nullptr; }
    // After Light(), inside the open ground pass (colour target of format `cfmt`, depth attachment of format `dfmt`): the fog quad + exposure over the lit pixels; the others are not written.
    bool DrawFog(SDL_GPURenderPass* rp, SDL_GPUCommandBuffer* cmd, const GroundLiveFrame& f, const GroundLiveFogParams& p, SDL_GPUTextureFormat cfmt, SDL_GPUTextureFormat dfmt);
    bool FogReady() const { return fog_.fs != nullptr; }
    // Clears the targets, fills the stencil from the slot texture (one draw per bit of the largest slot), then draws each group with the stencil EQUAL test.
    bool Run(SDL_GPUCommandBuffer* cmd, const GroundLiveFrame& f, const GroundLiveGroup* groups, int n);
    SDL_GPUTexture* Target(int i) const { return t_[i]; }   // the three raw G-buffer targets and their depth-stencil, for the NPC pass between Run() and Decode()
    SDL_GPUTexture* DepthStencil() const { return ds_; }
    int Width() const { return tw_; }
    int Height() const { return th_; }
    // DE-395 R10 (one-pass renderer): the same original programs run on the terrain geometry itself, lit and written to one colour target. The shader for
    // 1..4 biomes is compiled on first use (returns the SPIR-V file of the cache), OnePassBind sets its uniforms and textures inside an open pass.
    // kind 0: the material program; 1: the program that draws from a baked ground tile; 2: the program that bakes one; 3: draws a steep node (tile plus live cliffs); 4: bakes a steep node's tile (no cliffs). DE-395 D1, own program only
    // DE-395 F1: the fog volume atlas (onepass_fogvol.hlsl): the pass builds it each frame into a target of kFogVolW x kFogVolH, the tile program reads it
    static constexpr int kFogVolW = 64 * 32, kFogVolH = 36;
    void SetOnePassFogVolume(SDL_GPUTexture* t) { one_fogvol_ = t; }
    void OnePassGrassBind(SDL_GPURenderPass* rp, SDL_GPUCommandBuffer* cmd, const GroundLiveFrame& f, int w, int h, const float sun[4], const float sun_col[4], const float amb[4], const GroundLiveLightParams& light, const GrassVsValues* vs_values = nullptr);
    void OnePassFogVolDraw(SDL_GPURenderPass* rp, SDL_GPUCommandBuffer* cmd, const GroundLiveFrame& f, const float rays[3][4]);   // the pipeline is bound by the caller; rays: at the full-screen triangle's corners
    void SetOnePassWhite(float albedo) { one_white_ = albedo; }   // the light test of the one pass
    void SetOnePassFog(const GroundLiveFogParams& p) { one_fog_ = p; }   // DE-395 R12: used by programs that have the fog uniforms
    // NPC body (kind 9) / hair (kind 10) of the one pass: OnePassShader(1, true, kind) builds them; the caller makes the pipeline from OnePassNpcSpv
    const std::vector<uint32_t>& OnePassNpcSpv(int kind) const { return npc_spv_[kind - 9]; }
    void OnePassNpcUniforms(int kind, const GroundLiveFrame& f, int w, int h, const float sun[4], const float sun_col[4], const float amb[4]);
    void OnePassNpcSet(int kind, const char* name, const float* data, int n);
    void OnePassNpcPush(SDL_GPUCommandBuffer* cmd, int kind);
    void OnePassNpcLight(SDL_GPUTextureSamplerBinding out[4], const GroundLiveFrame& f, const GroundLiveLightParams& light);   // s12..s15
    // buildings lit per vertex (kinds 13 vertex, 14 / 15 pixel): the vertex block (pushed after the draw's own) and the pixel constants
    const std::vector<uint8_t>* OnePassHubVertex(const GroundLiveFrame& f, int w, int h, const float sun[4], const float sun_col[4], const float amb[4], const float vp[16]);
    void OnePassHubPixel(SDL_GPUCommandBuffer* cmd, float alpha_test);
    const char* OnePassShader(int biomes, bool install_light, int kind = 0);   // kinds 7 / 8: E3 blade vertex / pixel program
    void OnePassBind(SDL_GPURenderPass* rp, SDL_GPUCommandBuffer* cmd, const GroundLiveFrame& f, const GroundLiveGroup& g, int w, int h, const float sun[4], const float sun_col[4], const float amb[4], const GroundLiveLightParams* light,   // light != null: the install light variant
                     SDL_GPUTexture* tile_albedo = nullptr, SDL_GPUTexture* tile_normal = nullptr, bool cliffs = false);   // cliffs: the steep-node tile variant of the group   // both set: the tile variant
    void OnePassTile(SDL_GPUCommandBuffer* cmd, const float tile[4], int layer, float boost = 1.f, float coarse = 0.f);   // boost: the extra tile size of a steep node   // after OnePassBind of the tile variant: the node's tile
    // textures and uniforms of the bake variant (kind 2): the caller draws the node's mesh from above into the tile's two targets
    void OnePassBakeBind(SDL_GPURenderPass* rp, SDL_GPUCommandBuffer* cmd, const GroundLiveFrame& f, const GroundLiveGroup& g, int side, bool no_cliffs = false);
    static constexpr int kOnePassSamplers = 15, kTileSamplers = 16;
    void SetPhase(int p) { phase_ = p; }   // measurement: shade one quad in eight (-1: all)
private:
    struct Variant {
        SDL_GPUShader* fs = nullptr; SDL_GPUGraphicsPipeline* pipe = nullptr;
        std::vector<unsigned char> ub; std::vector<std::pair<std::string, std::pair<unsigned, unsigned>>> mem;   // name -> (offset, array stride)
        unsigned ub_size = 0;
    };
    SDL_GPUSampler* aniso_ = nullptr; SDL_GPUSampler* tile_aniso_ = nullptr; SDL_GPUSampler* tile_clamp_ = nullptr;   // the tile bake; a draw test
    GroundLiveFogParams one_fog_; void SetOneFog(Variant& v); SDL_GPUTexture* one_fogvol_ = nullptr; Variant one_[36]; std::string one_glue_, own_glue_, fogvol_glue_, vlight_glue_, one_path_[36]; std::vector<std::string> one_deps_; std::vector<uint32_t> npc_spv_[2]; float one_white_ = 0.f;
    SDL_GPUDevice* dev_ = nullptr; SDL_GPUShader* vs_ = nullptr; Variant var_[4]; Variant far_;
    SDL_GPUSampler* nearest_ = nullptr; SDL_GPUSampler* linear_ = nullptr; SDL_GPUSampler* biased_[2] = {};
    struct Set { SDL_GPUTexture* t[3] = {}; SDL_GPUTexture *ds = nullptr, *lit = nullptr, *rgb = nullptr, *aux = nullptr; int w = 0, h = 0; bool Empty() const { return !t[0]; } };
    Set Pack() const { Set s; for (int i = 0; i < 3; ++i) s.t[i] = t_[i]; s.ds = ds_; s.lit = lit_; s.rgb = rgb_; s.aux = aux_; s.w = tw_; s.h = th_; return s; }
    void Unpack(const Set& s) { for (int i = 0; i < 3; ++i) t_[i] = s.t[i]; ds_ = s.ds; lit_ = s.lit; rgb_ = s.rgb; aux_ = s.aux; tw_ = s.w; th_ = s.h; }
    void ReleaseSet(Set& s) { for (SDL_GPUTexture* x : { s.t[0], s.t[1], s.t[2], s.ds, s.lit, s.rgb, s.aux }) if (x) SDL_ReleaseGPUTexture(dev_, x); s = Set{}; }
    Set alt_[4]; int alt_rr_ = 0;   // DE-362: the target sets of the other dynres levels (made once, swapped in on a change)
    SDL_GPUTexture* t_[3] = {}; SDL_GPUTexture* ds_ = nullptr; Variant dec_, bits_[5], light_, dbg_; SDL_GPUShader* light_vs_ = nullptr; Variant light_vsv_; SDL_GPUTexture* lit_ = nullptr; SDL_GPUTexture* rgb_ = nullptr; SDL_GPUTexture* aux_ = nullptr; SDL_GPUShader* cls_fs_ = nullptr; int tw_ = 0, th_ = 0, phase_ = -1; bool ready_ = false;
    Variant bake_[4]; bool bake_ok_ = false; Variant fetch_; SDL_GPUSampler* repeat_ = nullptr; const GroundLiveCacheView* cache_view_ = nullptr;
    static void SetIn(Variant& v, const std::string& name, const float* val, int count, int idx = 0);
    void FillGroup(Variant& v, const GroundLiveFrame& f, const GroundLiveGroup& grp, int tw, int th, SDL_GPUTextureSamplerBinding* tb);
    Variant fog_; struct FogPipe { SDL_GPUTextureFormat c = SDL_GPU_TEXTUREFORMAT_INVALID, d = SDL_GPU_TEXTUREFORMAT_INVALID; SDL_GPUGraphicsPipeline* pipe = nullptr; } fog_pipes_[4]; int n_fog_pipes_ = 0;   // one pipeline per (colour, depth) format of the ground pass
};

}   // namespace md
