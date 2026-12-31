#include "grass_pass.h"
#include "grass_glue.h"
#include "kenshi_hlsl.h"
#include "spirv_combine.h"
#include <monkey_dust/render/gpu_sampler_texture.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_timer.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>

namespace md::grasspass {
namespace {

struct Stage { SDL_GPUShader* sh = nullptr; std::map<std::string, std::pair<uint32_t, uint32_t>> mem; uint32_t size = 0; };

struct State {
    SDL_GPUDevice* dev = nullptr;
    std::string kd;
    Stage vs, fs;
    SDL_GPUGraphicsPipeline* pipe = nullptr;
    SDL_GPUGraphicsPipeline* one = nullptr; SDL_GPUShader* one_fs = nullptr;
    SDL_GPUGraphicsPipeline* one_depth = nullptr; SDL_GPUGraphicsPipeline* one_equal = nullptr; Stage depth_fs; Stage mask_vs, mask_fs; SDL_GPUGraphicsPipeline* mask_pipe = nullptr; SDL_GPUSampler* mask_point = nullptr; std::vector<SDL_GPUTexture*> mask;   // MD_ONEPASS_GRASSPREPASS: depth of the blades first, then shading where the depth is equal   // the one-pass variant (one colour target, D32 depth)
    SDL_GPUSampler* smp = nullptr;
    GpuTexture none;                       // interiorClip: (0, 0, 0, 0) = no interior clip
    SDL_GPUBuffer *vbo = nullptr, *ibo = nullptr;
    Mesh mesh;
    std::vector<std::unique_ptr<GpuTexture>> tex;   // one per run
    float phase = 0.f;
    bool ready = false;
};
State S;

bool Build(Stage& st, const std::string& glue, const std::vector<std::string>& deps, char stage, int samplers, const char* what) {
    hlsl::Compiled c;
    if (!hlsl::Compile(glue, deps, stage, c)) { fprintf(stderr, "[Grass] %s: %s\n", what, c.log.c_str()); return false; }
    if (!c.valid) { fprintf(stderr, "[Grass] %s: SPIR-V validation failed, program skipped: %s\n", what, c.valid_log.c_str()); return false; }
    std::vector<hlsl::UniformMember> m;
    if (!hlsl::GlobalBlockMembers(c.spv, m, st.size)) st.size = 0;
    for (const auto& u : m) st.mem[u.name] = { u.offset, u.array_stride };
    SDL_GPUShaderCreateInfo si = {}; si.code = (const Uint8*)c.spv.data(); si.code_size = c.spv.size() * 4; si.entrypoint = "main"; si.format = SDL_GPU_SHADERFORMAT_SPIRV;
    si.stage = stage == 'v' ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT; si.num_samplers = samplers; si.num_uniform_buffers = st.size ? 1 : 0;
    st.sh = SDL_CreateGPUShader(S.dev, &si);
    if (!st.sh) { fprintf(stderr, "[Grass] %s: SDL_CreateGPUShader: %s\n", what, SDL_GetError()); return false; }
    fprintf(stderr, "[Grass] %s OK: %zu words, $Global %u bytes, %zu members (%s)\n", what, c.spv.size(), st.size, m.size(), c.from_cache ? "cache" : "compiled");
    return true;
}

struct Ub {
    const Stage& st; std::vector<uint8_t> b;
    explicit Ub(const Stage& s) : st(s), b(s.size + 16, 0) {}
    void set(const char* name, const float* v, int n, int idx = 0) {
        auto it = st.mem.find(name); if (it == st.mem.end()) return;
        const uint32_t off = it->second.first + (it->second.second ? it->second.second : 16u) * idx;
        if (off + 4 * n <= b.size()) memcpy(&b[off], v, 4 * n);
    }
};

SDL_GPUBuffer* Upload(const void* data, uint32_t bytes, SDL_GPUBufferUsageFlags usage) {
    SDL_GPUBufferCreateInfo bi = {}; bi.usage = usage; bi.size = bytes;
    SDL_GPUBuffer* b = SDL_CreateGPUBuffer(S.dev, &bi);
    SDL_GPUTransferBufferCreateInfo ti = {}; ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD; ti.size = bytes;
    SDL_GPUTransferBuffer* t = SDL_CreateGPUTransferBuffer(S.dev, &ti);
    if (!b || !t) { if (b) SDL_ReleaseGPUBuffer(S.dev, b); if (t) SDL_ReleaseGPUTransferBuffer(S.dev, t); return nullptr; }
    void* p = SDL_MapGPUTransferBuffer(S.dev, t, false); memcpy(p, data, bytes); SDL_UnmapGPUTransferBuffer(S.dev, t);
    SDL_GPUCommandBuffer* cb = SDL_AcquireGPUCommandBuffer(S.dev);
    SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cb);
    SDL_GPUTransferBufferLocation src = { t, 0 }; SDL_GPUBufferRegion dst = { b, 0, bytes };
    SDL_UploadToGPUBuffer(cp, &src, &dst, false);
    SDL_EndGPUCopyPass(cp); SDL_SubmitGPUCommandBuffer(cb);
    SDL_ReleaseGPUTransferBuffer(S.dev, t);
    return b;
}

// wind phase += dt (s) x speed 0.3 x pi, wrapped at 2 pi; time = phase, frequency = 2.0 (the distribution), direction = wind (1, 0, 0) x sway length (wind factor x 3).
Ub VertexUniforms(const float* view_proj, const float* cam, float dt) {
    S.phase += dt * 0.3f * 3.14159265f; if (S.phase > 3.14159265f * 2.f) S.phase -= 3.14159265f * 2.f;
    Ub vu(S.vs);
    for (int c = 0; c < 4; ++c) vu.set("md_vp", view_proj + 4 * c, 4, c);
    const float time = S.phase, freq = 2.0f * 10.f, dir[3] = { 3.0f / 10.f, 0.f, 0.f }, fade = 1000.f / 10.f, gh = 1.0f / 10.f;   // units -> metres
    vu.set("md_time", &time, 1); vu.set("md_frequency", &freq, 1); vu.set("md_direction", dir, 3); vu.set("md_camPos", cam, 3); vu.set("md_fadeRange", &fade, 1); vu.set("md_grassHeight", &gh, 1);
    return vu;
}

struct Drawn { int draws = 0, pages_seen = 0, pages_vis = 0; size_t blades = 0; };

// every visible page of every run; bind_run(i) binds the run's textures
template <class Bind> Drawn DrawPages(SDL_GPURenderPass* rp, const float* view_proj, Bind bind_run) {
    int drawn = 0, pages_seen = 0, pages_vis = 0; size_t blades_vis = 0;
    static const bool cull = !getenv("MD_GRASS_CULL") || getenv("MD_GRASS_CULL")[0] != '0';   // page culling is on; MD_GRASS_CULL=0 draws every page as before
    size_t pg = 0;
    for (size_t i = 0; i < S.mesh.runs.size() && i < S.tex.size(); ++i) {
        const Run& r = S.mesh.runs[i];
        const size_t pg0 = pg;
        while (pg < S.mesh.pages.size() && S.mesh.pages[pg].run == (int)i) ++pg;
        if (!r.index_count || !S.tex[i]->SDLTexture()) continue;
        bind_run(i);
        if (!cull) { SDL_DrawGPUIndexedPrimitives(rp, r.index_count, 1, r.first_index, 0, 0); ++drawn; pages_seen += (int)(pg - pg0); pages_vis += (int)(pg - pg0); for (size_t j = pg0; j < pg; ++j) blades_vis += S.mesh.pages[j].blades; continue; }
        uint32_t first = 0, count = 0;    // consecutive visible pages are one draw
        for (size_t j = pg0; j < pg; ++j) {
            const md::grasspass::Page& P = S.mesh.pages[j]; ++pages_seen;
            if (!md::world::PageVisible(view_proj, P.box)) continue;
            ++pages_vis; blades_vis += P.blades;
            if (count && first + count == P.first_index) count += P.index_count;
            else { if (count) { SDL_DrawGPUIndexedPrimitives(rp, count, 1, first, 0, 0); ++drawn; } first = P.first_index; count = P.index_count; }
        }
        if (count) { SDL_DrawGPUIndexedPrimitives(rp, count, 1, first, 0, 0); ++drawn; }
    }
    return { drawn, pages_seen, pages_vis, blades_vis };
}

}  // namespace

void Build(const std::vector<md::world::Blade>& blades, const md::world::Foliage& f, Mesh& out) {
    out = Mesh{};
    std::vector<size_t> order(blades.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    auto pk = [&](size_t i) { return md::world::GrassCellKey(blades[i].x, blades[i].z); };
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return blades[a].grass != blades[b].grass ? blades[a].grass < blades[b].grass : pk(a) < pk(b); });   // by record, then by page and cell inside it
    out.verts.reserve(blades.size() * 8); out.idx.reserve(blades.size() * 12);
    int cur = -1; int64_t curpage = 0; bool open = false;
    auto close_page = [&]() { if (open) out.pages.back().index_count = (uint32_t)out.idx.size() - out.pages.back().first_index; open = false; };
    for (size_t k : order) {
        const md::world::Blade& b = blades[k];
        const md::world::Grass& g = f.grass[b.grass];
        if (b.grass != cur) {
            close_page();
            if (cur >= 0) out.runs.back().index_count = (uint32_t)out.idx.size() - out.runs.back().first_index;
            Run r; r.grass = b.grass; r.first_index = (uint32_t)out.idx.size(); out.runs.push_back(r);
            std::string s = g.sprite; for (char& ch : s) if (ch == '\\') ch = '/';
            out.sprites.push_back(std::move(s)); cur = b.grass;
        }
        const int64_t key = pk(k);
        if (!open || key != curpage) {
            close_page(); curpage = key; open = true;
            Page pg; pg.blades = 0; pg.run = (int)out.runs.size() - 1; pg.first_index = (uint32_t)out.idx.size();
            for (int i = 0; i < 3; ++i) { pg.box.lo[i] = 1e30f; pg.box.hi[i] = -1e30f; }
            out.pages.push_back(pg);
        }
        const float cx = (float)(((double)b.x + 147456.0) / 10.0), cz = (float)(((double)b.z + 147456.0) / 10.0), cy = b.y / 10.f;
        const float hw = ((g.min_width * 9.f + (g.max_width * 17.f - g.min_width * 9.f) * b.u) * 0.5f) / 10.f;   // half of the width, in metres (GRASS_EXE_2026-11-15.md)
        const float hh = (g.min_height * 9.f + (g.max_height * 17.f - g.min_height * 9.f) * b.u) / 10.f;
        const float a = b.yaw * 0.01745329252f, ca = std::cos(a) * hw, sa = std::sin(a) * hw;
        const uint8_t col[4] = { (uint8_t)(b.colour & 255), (uint8_t)(b.colour >> 8 & 255), (uint8_t)(b.colour >> 16 & 255), (uint8_t)(b.colour >> 24) };   // layer colour map at the blade centre (GRASS_EXE_2026-11-15.md)
        auto quad = [&](float dx, float dz) {
            const uint32_t v0 = (uint32_t)out.verts.size();
            const Vertex v[4] = { { cx - dx, cy, cz - dz, { col[0], col[1], col[2], col[3] }, 0.f, 1.f }, { cx + dx, cy, cz + dz, { col[0], col[1], col[2], col[3] }, 1.f, 1.f },
                                  { cx - dx, cy + hh, cz - dz, { col[0], col[1], col[2], col[3] }, 0.f, 0.f }, { cx + dx, cy + hh, cz + dz, { col[0], col[1], col[2], col[3] }, 1.f, 0.f } };
            out.verts.insert(out.verts.end(), v, v + 4);
            const uint32_t i6[6] = { v0, v0 + 1, v0 + 2, v0 + 1, v0 + 3, v0 + 2 };
            out.idx.insert(out.idx.end(), i6, i6 + 6);
        };
        ++out.pages.back().blades;
        quad(ca, sa);
        if (g.cross_quads) quad(-sa, ca);
        md::world::PageBox& bx = out.pages.back().box;   // the blade box plus the sway margin of the vertex program (direction 0.3 m, a metre to be safe)
        const float r = std::fabs(hw) * 1.5f + 1.f;
        bx.lo[0] = std::min(bx.lo[0], cx - r); bx.hi[0] = std::max(bx.hi[0], cx + r); bx.lo[1] = std::min(bx.lo[1], cy - 1.f); bx.hi[1] = std::max(bx.hi[1], cy + hh + 1.f);
        bx.lo[2] = std::min(bx.lo[2], cz - r); bx.hi[2] = std::max(bx.hi[2], cz + r);
    }
    close_page();
    if (cur >= 0) out.runs.back().index_count = (uint32_t)out.idx.size() - out.runs.back().first_index;
    out.blades = blades.size();
}

bool Init(SDL_GPUDevice* dev, const std::string& kd) {
    if (S.ready) return true;
    if (!dev || kd.empty()) return false;
    S.dev = dev; S.kd = kd;
    const std::string dir = kd + "/data/materials/deferred/", src = dir + "foliage.hlsl";
    if (!std::filesystem::exists(src)) return false;
    std::vector<std::string> deps = { src };
    for (const char* d : { "common", "deferred", "forward", "post" }) {
        const std::string p = kd + "/data/materials/" + d;
        if (!std::filesystem::exists(p)) continue;
        for (const auto& e : std::filesystem::directory_iterator(p)) if (e.path().extension() == ".hlsl" && e.path().string() != src) deps.push_back(e.path().string());
    }
    if (!Build(S.vs, VertexGlue(src), deps, 'v', 0, "vertex (foliage.hlsl grass_vs)")) return false;
    if (!Build(S.fs, FragmentGlue(src), deps, 'f', 4, "fragment (foliage.hlsl grass_fs)")) return false;
    { GpuSamplerDesc sd; const uint8_t zero[4] = { 0, 0, 0, 0 }; S.none.InitFromMemory(zero, 1, 1, sd); if (!S.none.SDLTexture()) return false; }
    SDL_GPUSamplerCreateInfo sci = {}; sci.min_filter = sci.mag_filter = SDL_GPU_FILTER_LINEAR; sci.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    sci.address_mode_u = sci.address_mode_v = sci.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT; sci.max_lod = 1000.f;
    S.smp = SDL_CreateGPUSampler(dev, &sci);
    if (!S.smp) return false;
    SDL_GPUVertexBufferDescription vb = {}; vb.slot = 0; vb.pitch = sizeof(Vertex); vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    SDL_GPUVertexAttribute va[3] = {};
    va[0] = { 0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0 }; va[1] = { 1, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, 12 }; va[2] = { 2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 16 };
    SDL_GPUColorTargetDescription ct[3] = {};
    ct[0].format = ct[1].format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM; ct[2].format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
    SDL_GPUGraphicsPipelineCreateInfo gi = {}; gi.vertex_shader = S.vs.sh; gi.fragment_shader = S.fs.sh; gi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    gi.vertex_input_state.vertex_buffer_descriptions = &vb; gi.vertex_input_state.num_vertex_buffers = 1; gi.vertex_input_state.vertex_attributes = va; gi.vertex_input_state.num_vertex_attributes = 3;
    gi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL; gi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    gi.depth_stencil_state.enable_depth_test = true; gi.depth_stencil_state.enable_depth_write = true; gi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
    gi.target_info.color_target_descriptions = ct; gi.target_info.num_color_targets = 3; gi.target_info.has_depth_stencil_target = true; gi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT;
    S.pipe = SDL_CreateGPUGraphicsPipeline(dev, &gi);
    if (!S.pipe) { fprintf(stderr, "[Grass] pipeline: %s\n", SDL_GetError()); return false; }
    S.ready = true;
    fprintf(stderr, "[Grass] ready\n");
    return true;
}

bool Ready() { return S.ready; }
size_t Blades() { return S.mesh.blades; }

namespace {
void ReleaseMasks() {
    for (SDL_GPUTexture* m : S.mask) if (m) SDL_ReleaseGPUTexture(S.dev, m);
    S.mask.clear();
}
// MD_ONEPASS_GRASSMASK (G1b): one R8 texture with mips per sprite, holding its alpha
void BuildMasks() {
    if (!S.mask_pipe) {
        if (!Build(S.mask_vs, MaskVsGlue(), {}, 'v', 0, "alpha mask vertex") || !Build(S.mask_fs, MaskGlue(), {}, 'f', 1, "alpha mask")) return;
        SDL_GPUColorTargetDescription ct = {}; ct.format = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
        SDL_GPUGraphicsPipelineCreateInfo gi = {}; gi.vertex_shader = S.mask_vs.sh; gi.fragment_shader = S.mask_fs.sh; gi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        gi.target_info.color_target_descriptions = &ct; gi.target_info.num_color_targets = 1;
        S.mask_pipe = SDL_CreateGPUGraphicsPipeline(S.dev, &gi);
        SDL_GPUSamplerCreateInfo sm = {}; sm.min_filter = sm.mag_filter = SDL_GPU_FILTER_NEAREST; sm.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST; sm.max_lod = 32.f;
        sm.address_mode_u = sm.address_mode_v = sm.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        S.mask_point = SDL_CreateGPUSampler(S.dev, &sm);
        if (!S.mask_pipe || !S.mask_point) { fprintf(stderr, "[Grass] alpha mask pipeline: %s\n", SDL_GetError()); return; }
    }
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(S.dev);
    if (!cmd) return;
    size_t bytes = 0;
    for (auto& t : S.tex) {
        S.mask.push_back(nullptr);
        if (!t->SDLTexture() || t->Width() <= 0 || t->Height() <= 0) continue;
        int levels = 1;
        while ((std::max(t->Width(), t->Height()) >> levels) > 0) ++levels;
        SDL_GPUTextureCreateInfo ti = {}; ti.type = SDL_GPU_TEXTURETYPE_2D; ti.format = SDL_GPU_TEXTUREFORMAT_R8_UNORM; ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ti.width = (Uint32)t->Width(); ti.height = (Uint32)t->Height(); ti.layer_count_or_depth = 1; ti.num_levels = (Uint32)levels;
        S.mask.back() = SDL_CreateGPUTexture(S.dev, &ti);
        if (!S.mask.back()) continue;
        for (int l = 0; l < levels; ++l) {
            const float mip[4] = { 1.f / (float)std::max(1, t->Width() >> l), 1.f / (float)std::max(1, t->Height() >> l), (float)l, 0.f };
            bytes += (size_t)std::max(1, t->Width() >> l) * std::max(1, t->Height() >> l);
            SDL_GPUColorTargetInfo out = {}; out.texture = S.mask.back(); out.mip_level = (Uint32)l; out.load_op = SDL_GPU_LOADOP_DONT_CARE; out.store_op = SDL_GPU_STOREOP_STORE;
            SDL_GPURenderPass* rp = SDL_BeginGPURenderPass(cmd, &out, 1, nullptr);
            if (!rp) break;
            SDL_BindGPUGraphicsPipeline(rp, S.mask_pipe);
            const SDL_GPUTextureSamplerBinding src = { t->SDLTexture(), S.mask_point };
            SDL_BindGPUFragmentSamplers(rp, 0, &src, 1);
            SDL_PushGPUFragmentUniformData(cmd, 0, mip, sizeof(mip));
            SDL_DrawGPUPrimitives(rp, 3, 1, 0, 0);
            SDL_EndGPURenderPass(rp);
        }
    }
    SDL_SubmitGPUCommandBuffer(cmd);
    fprintf(stderr, "[Grass] alpha masks: %zu sprites, %zu KiB\n", S.mask.size(), bytes / 1024);
}
}  // namespace

void SetMesh(Mesh&& m) {
    if (!S.ready) return;
    const uint64_t t0 = SDL_GetTicksNS();
    if (S.vbo) { SDL_ReleaseGPUBuffer(S.dev, S.vbo); S.vbo = nullptr; }
    if (S.ibo) { SDL_ReleaseGPUBuffer(S.dev, S.ibo); S.ibo = nullptr; }
    for (auto& t : S.tex) if (t) t->Shutdown();
    S.tex.clear();
    ReleaseMasks();
    S.mesh = std::move(m);
    if (S.mesh.idx.empty()) return;
    S.vbo = Upload(S.mesh.verts.data(), (uint32_t)(S.mesh.verts.size() * sizeof(Vertex)), SDL_GPU_BUFFERUSAGE_VERTEX);
    S.ibo = Upload(S.mesh.idx.data(), (uint32_t)(S.mesh.idx.size() * 4), SDL_GPU_BUFFERUSAGE_INDEX);
    for (const std::string& sp : S.mesh.sprites) {
        auto t = std::make_unique<GpuTexture>();
        if (!t->InitFromFile((S.kd + "/" + (sp.rfind("./", 0) == 0 ? sp.substr(2) : sp)).c_str())) fprintf(stderr, "[Grass] texture missing: %s\n", sp.c_str());
        S.tex.push_back(std::move(t));
    }
    if (getenv("MD_ONEPASS_GRASSMASK")) BuildMasks();
    fprintf(stderr, "[Grass] mesh: %zu blades, %zu verts, %zu indices, %zu runs, SetMesh %.1f ms\n", S.mesh.blades, S.mesh.verts.size(), S.mesh.idx.size(), S.mesh.runs.size(), (double)(SDL_GetTicksNS() - t0) / 1e6);
}

void Record(const Frame& f) {
    if (!S.ready || !S.vbo || !S.ibo || !f.cmd || !f.terrain_depth || !f.view_proj) return;
    SDL_GPUColorTargetInfo cti[3] = {};
    for (int i = 0; i < 3; ++i) { cti[i].texture = f.target[i]; cti[i].load_op = f.clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD; cti[i].store_op = SDL_GPU_STOREOP_STORE; }
    cti[0].clear_color = { 0.f, 0.5f, 0.f, 0.f };   // albedo = YCoCg with the chroma at 0.5 = neutral: decodePixel (gbuffer.hlsl edgeFilterChroma) borrows chroma from the neighbours, a texel cleared to 0 gave a chroma of -0.5 to every dark or isolated blade pixel (the magenta specks)
    SDL_GPUDepthStencilTargetInfo dti = {}; dti.texture = f.depth; dti.load_op = SDL_GPU_LOADOP_CLEAR; dti.clear_depth = 1.f; dti.store_op = SDL_GPU_STOREOP_DONT_CARE;
    dti.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE; dti.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE; dti.cycle = false;
    SDL_GPURenderPass* rp = SDL_BeginGPURenderPass(f.cmd, cti, 3, &dti);
    if (!rp) return;
    const Ub vu = VertexUniforms(f.view_proj, f.cam, f.dt);
    Ub fu(S.fs);
    const float thr = 0.6f, far1 = f.far_clip, vpt4[4] = { (float)f.w, (float)f.h, 1.f / (float)f.w, 1.f / (float)f.h }, wh = -1e5f, wet = 0.f, tol = 0.f;
    fu.set("md_threshold", &thr, 1); fu.set("md_farClip", &far1, 1); fu.set("md_cameraPos", f.cam, 3); fu.set("md_viewport", vpt4, 4); fu.set("md_waterHeightRel", &wh, 1); fu.set("md_wetness", &wet, 1); fu.set("md_depthTol", &tol, 1);
    SDL_BindGPUGraphicsPipeline(rp, S.pipe);
    SDL_GPUBufferBinding vb = { S.vbo, 0 }; SDL_BindGPUVertexBuffers(rp, 0, &vb, 1);
    SDL_GPUBufferBinding ib = { S.ibo, 0 }; SDL_BindGPUIndexBuffer(rp, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
    SDL_PushGPUVertexUniformData(f.cmd, 0, vu.b.data(), (Uint32)vu.b.size());
    SDL_PushGPUFragmentUniformData(f.cmd, 0, fu.b.data(), (Uint32)fu.b.size());
    SDL_GPUViewport vp = { 0.f, 0.f, (float)f.w, (float)f.h, 0.f, 1.f }; SDL_SetGPUViewport(rp, &vp);
    const Drawn d = DrawPages(rp, f.view_proj, [&](size_t i) {
        SDL_GPUTextureSamplerBinding tb[4] = { { S.none.SDLTexture(), S.none.SDLSampler() }, { S.tex[i]->SDLTexture(), S.smp }, { S.tex[i]->SDLTexture(), S.smp }, { f.terrain_depth, S.none.SDLSampler() } };
        SDL_BindGPUFragmentSamplers(rp, 0, tb, 4);
    });
    SDL_EndGPURenderPass(rp);
    static int logged = 0, last_vis = -1; if (logged++ % 600 == 0 || d.pages_vis != last_vis) fprintf(stderr, "[Grass] pass drew %d draws for %zu runs, cells visible %d of %d, blades drawn %zu of %zu\n", d.draws, S.mesh.runs.size(), d.pages_vis, d.pages_seen, d.blades, S.mesh.blades);
    last_vis = d.pages_vis;
}

bool InitOnePass(const char* fragment_spv, SDL_GPUTextureFormat colour) {
    if (S.one) return true;
    if (!S.ready || !fragment_spv) return false;
    size_t bytes = 0;
    void* code = SDL_LoadFile(fragment_spv, &bytes);
    if (!code) { fprintf(stderr, "[Grass] one pass: cannot read %s\n", fragment_spv); return false; }
    SDL_GPUShaderCreateInfo si = {}; si.code = (const Uint8*)code; si.code_size = bytes; si.entrypoint = "main"; si.format = SDL_GPU_SHADERFORMAT_SPIRV; si.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
    si.num_samplers = 16; si.num_uniform_buffers = 1;
    S.one_fs = SDL_CreateGPUShader(S.dev, &si);
    SDL_free(code);
    if (!S.one_fs) { fprintf(stderr, "[Grass] one pass: %s\n", SDL_GetError()); return false; }
    SDL_GPUVertexBufferDescription vb = {}; vb.slot = 0; vb.pitch = sizeof(Vertex); vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    SDL_GPUVertexAttribute va[3] = {};
    va[0] = { 0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0 }; va[1] = { 1, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, 12 }; va[2] = { 2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 16 };
    SDL_GPUColorTargetDescription ct = {}; ct.format = colour;
    SDL_GPUGraphicsPipelineCreateInfo gi = {}; gi.vertex_shader = S.vs.sh; gi.fragment_shader = S.one_fs; gi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    gi.vertex_input_state.vertex_buffer_descriptions = &vb; gi.vertex_input_state.num_vertex_buffers = 1; gi.vertex_input_state.vertex_attributes = va; gi.vertex_input_state.num_vertex_attributes = 3;
    gi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL; gi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    gi.depth_stencil_state.enable_depth_test = true; gi.depth_stencil_state.enable_depth_write = true; gi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
    gi.target_info.color_target_descriptions = &ct; gi.target_info.num_color_targets = 1; gi.target_info.has_depth_stencil_target = true; gi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
    S.one = SDL_CreateGPUGraphicsPipeline(S.dev, &gi);
    if (!S.one) fprintf(stderr, "[Grass] one pass pipeline: %s\n", SDL_GetError());
    if (S.one && getenv("MD_ONEPASS_GRASSPREPASS") && Build(S.depth_fs, DepthGlue(getenv("MD_ONEPASS_GRASSMASK") != nullptr), {}, 'f', 1, "one pass blade depth")) {
        gi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_EQUAL; gi.depth_stencil_state.enable_depth_write = false;
        S.one_equal = SDL_CreateGPUGraphicsPipeline(S.dev, &gi);
        gi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS; gi.depth_stencil_state.enable_depth_write = true;
        gi.fragment_shader = S.depth_fs.sh; ct.blend_state.enable_color_write_mask = true; ct.blend_state.color_write_mask = 0;
        S.one_depth = SDL_CreateGPUGraphicsPipeline(S.dev, &gi);
        if (!S.one_equal || !S.one_depth) fprintf(stderr, "[Grass] one pass depth pipelines: %s\n", SDL_GetError());
    }
    return S.one != nullptr;
}

void DrawOnePass(SDL_GPURenderPass* rp, SDL_GPUCommandBuffer* cmd, const float* view_proj, const float* cam, float dt, void (*bind_shading)(SDL_GPURenderPass*, SDL_GPUCommandBuffer*, void*), void* user, bool vertices_only, int part) {
    if (!S.one || !S.vbo || !S.ibo) return;
    const bool split = S.one_depth && S.one_equal;
    if (part == 1 && !split) return;
    static const bool still = getenv("MD_ONEPASS_GRASSSTILL") != nullptr;   // picture comparisons: no wind
    const Ub vu = VertexUniforms(view_proj, cam, still || (part == 2 && split) ? 0.f : dt);   // the colour part keeps the wind phase of the depth part
    SDL_BindGPUGraphicsPipeline(rp, S.one);
    SDL_GPUBufferBinding vb = { S.vbo, 0 }; SDL_BindGPUVertexBuffers(rp, 0, &vb, 1);
    SDL_GPUBufferBinding ib = { S.ibo, 0 }; SDL_BindGPUIndexBuffer(rp, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
    SDL_PushGPUVertexUniformData(cmd, 0, vu.b.data(), (Uint32)vu.b.size());
    if (part != 1) bind_shading(rp, cmd, user);
    const SDL_Rect one_pixel = { 0, 0, 1, 1 };   // measurement: the vertex cost alone
    if (vertices_only) SDL_SetGPUScissor(rp, &one_pixel);
    auto bind_run = [&](size_t i) {
        SDL_GPUTextureSamplerBinding tb[3] = { { S.none.SDLTexture(), S.none.SDLSampler() }, { S.tex[i]->SDLTexture(), S.smp }, { S.tex[i]->SDLTexture(), S.smp } };
        SDL_BindGPUFragmentSamplers(rp, 0, tb, 3);
    };
    // visible pages nearest first, one draw each: early depth drops the blades behind
    struct Near { float d2; int page; };
    static Near list[4096];
    static int last_vis = -1;
    int n = 0;
    for (size_t j = 0; j < S.mesh.pages.size() && n < 4096; ++j) {
        const Page& P = S.mesh.pages[j];
        if (!md::world::PageVisible(view_proj, P.box) || (size_t)P.run >= S.tex.size() || !S.tex[P.run]->SDLTexture()) continue;
        const float dx = 0.5f * (P.box.lo[0] + P.box.hi[0]) - cam[0], dz = 0.5f * (P.box.lo[2] + P.box.hi[2]) - cam[2];
        list[n++] = { dx * dx + dz * dz, (int)j };
    }
    std::sort(list, list + n, [](const Near& x, const Near& y) { return x.d2 < y.d2; });
    auto draw = [&](auto&& bind) {
        int bound = -1;
        for (int j = 0; j < n; ++j) {
            const Page& P = S.mesh.pages[list[j].page];
            if (P.run != bound) { bind((size_t)P.run); bound = P.run; }
            SDL_DrawGPUIndexedPrimitives(rp, P.index_count, 1, P.first_index, 0, 0);
        }
    };
    if (split) {
        if (part != 2) {
            SDL_BindGPUGraphicsPipeline(rp, S.one_depth);
            draw([&](size_t i) { const SDL_GPUTextureSamplerBinding tb = { i < S.mask.size() && S.mask[i] ? S.mask[i] : S.tex[i]->SDLTexture(), S.smp }; SDL_BindGPUFragmentSamplers(rp, 0, &tb, 1); });
            if (part == 1) return;
        }
        SDL_BindGPUGraphicsPipeline(rp, S.one_equal);
        bind_shading(rp, cmd, user);
    }
    draw(bind_run);
    if (n != last_vis) {
        size_t blades = 0;
        for (int j = 0; j < n; ++j) blades += S.mesh.pages[list[j].page].blades;
        fprintf(stderr, "[Grass] one pass: cells visible %d of %zu, blades drawn %zu of %zu\n", n, S.mesh.pages.size(), blades, S.mesh.blades);
    }
    last_vis = n;
}

void Shutdown() {
    if (!S.dev) return;
    if (S.one) SDL_ReleaseGPUGraphicsPipeline(S.dev, S.one);
    if (S.one_fs) SDL_ReleaseGPUShader(S.dev, S.one_fs);
    if (S.one_depth) SDL_ReleaseGPUGraphicsPipeline(S.dev, S.one_depth);
    if (S.one_equal) SDL_ReleaseGPUGraphicsPipeline(S.dev, S.one_equal);
    if (S.depth_fs.sh) SDL_ReleaseGPUShader(S.dev, S.depth_fs.sh);
    ReleaseMasks();
    if (S.mask_pipe) SDL_ReleaseGPUGraphicsPipeline(S.dev, S.mask_pipe);
    if (S.mask_point) SDL_ReleaseGPUSampler(S.dev, S.mask_point);
    if (S.mask_vs.sh) SDL_ReleaseGPUShader(S.dev, S.mask_vs.sh);
    if (S.mask_fs.sh) SDL_ReleaseGPUShader(S.dev, S.mask_fs.sh);
    if (S.vbo) SDL_ReleaseGPUBuffer(S.dev, S.vbo);
    if (S.ibo) SDL_ReleaseGPUBuffer(S.dev, S.ibo);
    if (S.pipe) SDL_ReleaseGPUGraphicsPipeline(S.dev, S.pipe);
    if (S.vs.sh) SDL_ReleaseGPUShader(S.dev, S.vs.sh);
    if (S.fs.sh) SDL_ReleaseGPUShader(S.dev, S.fs.sh);
    if (S.smp) SDL_ReleaseGPUSampler(S.dev, S.smp);
    for (auto& t : S.tex) if (t) t->Shutdown();
    S.none.Shutdown();
    S = State{};
}

}  // namespace md::grasspass
