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
    SDL_GPUGraphicsPipeline* one[2] = {}; SDL_GPUShader* one_fs[2] = {};   // one pass: 0 per pixel, 1 per vertex (E3)
    SDL_GPUSampler* smp = nullptr;
    GpuTexture none;                       // interiorClip: (0, 0, 0, 0) = no interior clip
    Mesh mesh;
    std::vector<GpuTexture*> tex;   // one per run, into `sprites`
    std::map<std::string, std::unique_ptr<GpuTexture>> sprites;   // by install file, for the life of the pass: a swap loads only a name not seen
    // Two buffer sets written in turn: a new mesh goes into the one not drawn, a piece per frame, and is switched to when complete (the GPU may still read
    // the drawn one). Buffers are kept and grown only when too small; one staging buffer for both.
    struct Set { SDL_GPUBuffer *vbo = nullptr, *ibo = nullptr; uint32_t vbo_cap = 0, ibo_cap = 0; } set[2];
    int cur = 0;
    SDL_GPUTransferBuffer* staging = nullptr; uint32_t staging_cap = 0, copied = 0;
    Mesh next; std::vector<GpuTexture*> next_tex;   // the mesh being copied
    bool pending = false, live = false;   // a mesh waiting for FlushUpload; `set[cur]` holds `mesh`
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

// room for `bytes` in a buffer that is kept: a new one, half as big again, only when the old is too small
bool Room(SDL_GPUBuffer*& b, uint32_t& cap, uint32_t bytes, SDL_GPUBufferUsageFlags usage) {
    if (b && cap >= bytes) return true;
    if (b) SDL_ReleaseGPUBuffer(S.dev, b);
    cap = bytes + bytes / 2;
    SDL_GPUBufferCreateInfo bi = {}; bi.usage = usage; bi.size = cap;
    b = SDL_CreateGPUBuffer(S.dev, &bi);
    if (!b) cap = 0;
    return b != nullptr;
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
size_t Blades() { return S.pending ? S.next.blades : S.mesh.blades; }

static double s_upload_ms = 0.0;
static uint64_t s_tex_ns = 0;
static double s_copy_worst = 0.0, s_copy_sum = 0.0;
static int s_copy_frames = 0;
constexpr uint32_t kCopyPerFrame = 4u << 20;   // bytes of a replacing mesh copied in one frame
double TakeUploadMs() { const double v = s_upload_ms; s_upload_ms = 0.0; return v; }
void SetMesh(Mesh&& m) {
    if (!S.ready) return;
    const uint64_t t0 = SDL_GetTicksNS();
    S.pending = !m.idx.empty();
    S.copied = 0; s_copy_worst = s_copy_sum = 0.0; s_copy_frames = 0;
    if (!S.pending) { S.live = false; S.mesh = std::move(m); S.tex.clear(); S.next = Mesh{}; S.next_tex.clear(); return; }
    S.next = std::move(m);
    S.next_tex.clear();
    for (const std::string& sp : S.next.sprites) {
        std::unique_ptr<GpuTexture>& t = S.sprites[sp];
        if (!t) {
            t = std::make_unique<GpuTexture>();
            if (!t->InitFromFile((S.kd + "/" + (sp.rfind("./", 0) == 0 ? sp.substr(2) : sp)).c_str())) fprintf(stderr, "[Grass] texture missing: %s\n", sp.c_str());
        }
        S.next_tex.push_back(t.get());
    }
    s_tex_ns = SDL_GetTicksNS() - t0;
    s_upload_ms += (double)s_tex_ns / 1e6;
}

// The waiting mesh into the other buffer set, recorded in the frame's own command buffer (outside any pass): no submit of its own. `split` copies a
// piece per call while an older mesh is still drawn; with nothing drawn yet the whole mesh goes at once.
void FlushUpload(SDL_GPUCommandBuffer* cmd, bool split) {
    if (!S.ready || !S.pending || !cmd) return;
    const uint64_t t0 = SDL_GetTicksNS();
    const uint32_t vb = (uint32_t)(S.next.verts.size() * sizeof(Vertex)), ib = (uint32_t)(S.next.idx.size() * 4), total = vb + ib;
    State::Set& to_set = S.set[S.cur ^ 1];
    if (!Room(to_set.vbo, to_set.vbo_cap, vb, SDL_GPU_BUFFERUSAGE_VERTEX) || !Room(to_set.ibo, to_set.ibo_cap, ib, SDL_GPU_BUFFERUSAGE_INDEX)) return;
    if (!S.staging || S.staging_cap < total) {
        if (S.staging) SDL_ReleaseGPUTransferBuffer(S.dev, S.staging);
        SDL_GPUTransferBufferCreateInfo ti = {}; ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD; ti.size = total + total / 2;
        S.staging = SDL_CreateGPUTransferBuffer(S.dev, &ti);
        S.staging_cap = S.staging ? ti.size : 0;
        S.copied = 0;
        if (!S.staging) return;
    }
    const bool first = S.copied == 0;   // the first piece cycles both buffers, the later ones add to the same
    const uint32_t from = S.copied, end = split && S.live ? std::min(total, from + kCopyPerFrame) : total;
    char* to = static_cast<char*>(SDL_MapGPUTransferBuffer(S.dev, S.staging, first));
    if (!to) return;
    const uint32_t vend = std::min(end, vb), istart = std::max(from, vb);
    if (from < vend) std::memcpy(to + from, reinterpret_cast<const char*>(S.next.verts.data()) + from, vend - from);
    if (istart < end) std::memcpy(to + istart, reinterpret_cast<const char*>(S.next.idx.data()) + (istart - vb), end - istart);
    SDL_UnmapGPUTransferBuffer(S.dev, S.staging);
    SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
    if (from < vend) {
        SDL_GPUTransferBufferLocation src = { S.staging, from }; SDL_GPUBufferRegion dst = { to_set.vbo, from, vend - from };
        SDL_UploadToGPUBuffer(cp, &src, &dst, first);
    }
    if (istart < end) {
        SDL_GPUTransferBufferLocation src = { S.staging, istart }; SDL_GPUBufferRegion dst = { to_set.ibo, istart - vb, end - istart };
        SDL_UploadToGPUBuffer(cp, &src, &dst, istart == vb);
    }
    SDL_EndGPUCopyPass(cp);
    S.copied = end;
    const double copy = (double)(SDL_GetTicksNS() - t0) / 1e6;
    s_upload_ms += copy; s_copy_sum += copy; s_copy_worst = std::max(s_copy_worst, copy); ++s_copy_frames;
    if (end < total) return;
    S.mesh = std::move(S.next); S.next = Mesh{}; S.tex = S.next_tex; S.cur ^= 1; S.copied = 0; S.pending = false; S.live = true;
    fprintf(stderr, "[Grass] mesh: %zu blades, %zu verts, %zu indices, %zu runs, textures %.2f ms, buffers %.2f ms over %d frames, worst frame %.2f ms\n",
            S.mesh.blades, S.mesh.verts.size(), S.mesh.idx.size(), S.mesh.runs.size(), (double)s_tex_ns / 1e6, s_copy_sum, s_copy_frames, s_copy_worst);
}

void Record(const Frame& f) {
    FlushUpload(f.cmd, false);   // the chain may record only when its picture changes: no split
    if (!S.ready || !S.live || !f.cmd || !f.terrain_depth || !f.view_proj) return;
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
    SDL_GPUBufferBinding vb = { S.set[S.cur].vbo, 0 }; SDL_BindGPUVertexBuffers(rp, 0, &vb, 1);
    SDL_GPUBufferBinding ib = { S.set[S.cur].ibo, 0 }; SDL_BindGPUIndexBuffer(rp, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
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

float Phase() { return S.phase; }

bool InitOnePass(const char* fragment_spv, SDL_GPUTextureFormat colour, const char* vertex_spv, int slot) {
    if (S.one[slot]) return true;
    if (!S.ready || !fragment_spv) return false;
    size_t bytes = 0;
    void* code = SDL_LoadFile(fragment_spv, &bytes);
    if (!code) { fprintf(stderr, "[Grass] one pass: cannot read %s\n", fragment_spv); return false; }
    SDL_GPUShaderCreateInfo si = {}; si.code = (const Uint8*)code; si.code_size = bytes; si.entrypoint = "main"; si.format = SDL_GPU_SHADERFORMAT_SPIRV; si.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
    si.num_samplers = vertex_spv ? 3 : 16; si.num_uniform_buffers = 1;
    S.one_fs[slot] = SDL_CreateGPUShader(S.dev, &si);
    SDL_free(code);
    if (!S.one_fs[slot]) { fprintf(stderr, "[Grass] one pass: %s\n", SDL_GetError()); return false; }
    SDL_GPUShader* one_vs = nullptr;
    if (vertex_spv) {
        size_t vbytes = 0;
        void* vcode = SDL_LoadFile(vertex_spv, &vbytes);
        if (!vcode) { fprintf(stderr, "[Grass] one pass: cannot read %s\n", vertex_spv); return false; }
        SDL_GPUShaderCreateInfo vi = {}; vi.code = (const Uint8*)vcode; vi.code_size = vbytes; vi.entrypoint = "main"; vi.format = SDL_GPU_SHADERFORMAT_SPIRV; vi.stage = SDL_GPU_SHADERSTAGE_VERTEX;
        vi.num_samplers = 4; vi.num_uniform_buffers = 1;
        one_vs = SDL_CreateGPUShader(S.dev, &vi);
        SDL_free(vcode);
        if (!one_vs) { fprintf(stderr, "[Grass] one pass vertex: %s\n", SDL_GetError()); return false; }
    }
    SDL_GPUVertexBufferDescription vb = {}; vb.slot = 0; vb.pitch = sizeof(Vertex); vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    SDL_GPUVertexAttribute va[3] = {};
    va[0] = { 0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0 }; va[1] = { 1, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, 12 }; va[2] = { 2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 16 };
    SDL_GPUColorTargetDescription ct = {}; ct.format = colour;
    SDL_GPUGraphicsPipelineCreateInfo gi = {}; gi.vertex_shader = one_vs ? one_vs : S.vs.sh; gi.fragment_shader = S.one_fs[slot]; gi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    gi.vertex_input_state.vertex_buffer_descriptions = &vb; gi.vertex_input_state.num_vertex_buffers = 1; gi.vertex_input_state.vertex_attributes = va; gi.vertex_input_state.num_vertex_attributes = 3;
    gi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL; gi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    gi.depth_stencil_state.enable_depth_test = true; gi.depth_stencil_state.enable_depth_write = true; gi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
    gi.target_info.color_target_descriptions = &ct; gi.target_info.num_color_targets = 1; gi.target_info.has_depth_stencil_target = true; gi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
    S.one[slot] = SDL_CreateGPUGraphicsPipeline(S.dev, &gi);
    if (!S.one[slot]) fprintf(stderr, "[Grass] one pass pipeline: %s\n", SDL_GetError());
    if (one_vs) SDL_ReleaseGPUShader(S.dev, one_vs);
    return S.one[slot] != nullptr;
}

void DrawOnePass(SDL_GPURenderPass* rp, SDL_GPUCommandBuffer* cmd, const float* view_proj, const float* cam, float dt, void (*bind_shading)(SDL_GPURenderPass*, SDL_GPUCommandBuffer*, void*), void* user, bool vertices_only, int slot) {
    if (!S.one[slot] || !S.live) return;
    static const bool still = getenv("MD_ONEPASS_GRASSSTILL") != nullptr;   // picture comparisons: no wind
    const Ub vu = VertexUniforms(view_proj, cam, still ? 0.f : dt);
    SDL_BindGPUGraphicsPipeline(rp, S.one[slot]);
    SDL_GPUBufferBinding vb = { S.set[S.cur].vbo, 0 }; SDL_BindGPUVertexBuffers(rp, 0, &vb, 1);
    SDL_GPUBufferBinding ib = { S.set[S.cur].ibo, 0 }; SDL_BindGPUIndexBuffer(rp, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
    SDL_PushGPUVertexUniformData(cmd, 0, vu.b.data(), (Uint32)vu.b.size());
    bind_shading(rp, cmd, user);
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
    static bool full_said = false;
    if (n == 4096 && !full_said) { full_said = true; fprintf(stderr, "[Grass] one pass: the list of 4096 cells is full, further cells are not drawn\n"); }
    std::sort(list, list + n, [](const Near& x, const Near& y) { return x.d2 < y.d2; });
    auto draw = [&](auto&& bind) {
        int bound = -1;
        for (int j = 0; j < n; ++j) {
            const Page& P = S.mesh.pages[list[j].page];
            if (P.run != bound) { bind((size_t)P.run); bound = P.run; }
            SDL_DrawGPUIndexedPrimitives(rp, P.index_count, 1, P.first_index, 0, 0);
        }
    };
    draw(bind_run);
    static int calls = 0;
    if (calls++ % 600 == 0 || n != last_vis) {   // the same moments as the chain's line
        size_t blades = 0;
        for (int j = 0; j < n; ++j) blades += S.mesh.pages[list[j].page].blades;
        fprintf(stderr, "[Grass] one pass: cells visible %d of %zu, blades drawn %zu of %zu\n", n, S.mesh.pages.size(), blades, S.mesh.blades);
    }
    last_vis = n;
}

void Shutdown() {
    if (!S.dev) return;
    for (int i = 0; i < 2; ++i) { if (S.one[i]) SDL_ReleaseGPUGraphicsPipeline(S.dev, S.one[i]); if (S.one_fs[i]) SDL_ReleaseGPUShader(S.dev, S.one_fs[i]); }
    for (State::Set& b : S.set) { if (b.vbo) SDL_ReleaseGPUBuffer(S.dev, b.vbo); if (b.ibo) SDL_ReleaseGPUBuffer(S.dev, b.ibo); }
    if (S.staging) SDL_ReleaseGPUTransferBuffer(S.dev, S.staging);
    if (S.pipe) SDL_ReleaseGPUGraphicsPipeline(S.dev, S.pipe);
    if (S.vs.sh) SDL_ReleaseGPUShader(S.dev, S.vs.sh);
    if (S.fs.sh) SDL_ReleaseGPUShader(S.dev, S.fs.sh);
    if (S.smp) SDL_ReleaseGPUSampler(S.dev, S.smp);
    for (auto& t : S.sprites) if (t.second) t.second->Shutdown();
    S.none.Shutdown();
    S = State{};
}

}  // namespace md::grasspass
