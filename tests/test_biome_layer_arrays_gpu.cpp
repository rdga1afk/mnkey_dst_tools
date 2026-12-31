// Per-biome layer arrays on the GPU: six-layer diffuse + normal arrays from the install, resident size under a budget. Needs KENSHI_DIR and a GPU (skips otherwise).
#include <gtest/gtest.h>
#include <monkey_dust/render/biome_layer_arrays.h>
#include <monkey_dust/render/gpu_device.h>
#include <monkey_dust/world/biome_def.h>
#include <SDL3/SDL.h>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace md;

TEST(BiomeLayerArraysGpu, BuildsUnderBudget) {
    const char* dir = std::getenv("KENSHI_DIR");
    if (!dir || !*dir) GTEST_SKIP() << "KENSHI_DIR not set";
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) GTEST_SKIP() << "SDL_INIT_VIDEO failed";
    SDL_Window* win = SDL_CreateWindow("md_biome_arrays", 64, 64, SDL_WINDOW_HIDDEN | SDL_WINDOW_VULKAN);
    if (!win) { SDL_QuitSubSystem(SDL_INIT_VIDEO); GTEST_SKIP() << "no window"; }
    if (!GpuDevice::Get().Init(win)) { SDL_DestroyWindow(win); SDL_QuitSubSystem(SDL_INIT_VIDEO); GTEST_SKIP() << "no GPU"; }
    const std::string tex_dir = std::string(dir) + "/data/newland/land/textures";
    ASSERT_TRUE(BiomeRegistry::Get().LoadFromKenshi(dir, tex_dir.c_str()));
    const int n = BiomeRegistry::Get().BiomeCount();
    ASSERT_GT(n, 4);
    {
        BiomeLayerArrays arrays; arrays.SetBudgetBytes(128ull << 20);   // small budget so the eviction is exercised
        int built = 0; uint64_t frame = 0;
        for (int b = 0; b < n && built < 8; ++b) {
            ++frame;
            const BiomeLayerSet* s = arrays.Acquire(b, frame);
            if (!s) continue;
            ++built;
            EXPECT_NE(s->diffuse.SDLTexture(), nullptr);
            EXPECT_NE(s->normal.SDLTexture(), nullptr);
            // the budget holds except for the biome in use this frame
            EXPECT_LE(arrays.Cache().ResidentBytes(), (128ull << 20) + 120ull * 1024 * 1024);
        }
        printf("[biome_arrays] built %d biomes, resident %d (%.1f MB), builds %llu, evictions %llu\n", built, arrays.Cache().Resident(), arrays.Cache().ResidentBytes() / 1e6,
               (unsigned long long)arrays.Cache().Builds(), (unsigned long long)arrays.Cache().Evictions());
        EXPECT_GE(built, 4);
        EXPECT_GT(arrays.Cache().Evictions(), 0u);
    }
    {   // distance tiers: the same biomes as tails (4 or 6 mips dropped) are a fraction of the memory and of the load time
        BiomeLayerArrays arrays; arrays.SetBudgetBytes(256ull << 20);
        for (int tier : { 0, 2, 3 }) {
            arrays.Clear(); uint64_t frame = 0; int built = 0; const auto t0 = SDL_GetTicks();
            for (int b = 0; b < n && built < 8; ++b) { ++frame; const BiomeLayerSet* s = arrays.Acquire(b, frame, tier); if (!s) continue; ++built; EXPECT_NE(s->diffuse.SDLTexture(), nullptr); }
            const auto ms = SDL_GetTicks() - t0;
            printf("[biome_arrays] tier %d (%d mips dropped): %d biomes, resident %d (%.1f MB by the estimate), %.1f ms per biome\n", tier, tier * 2, built, arrays.Cache().Resident(), arrays.Cache().ResidentBytes() / 1e6, built ? (double)ms / built : 0.0);
            EXPECT_GE(built, 4);
        }
    }
    {   // the worker uploads in pieces: its arrays hold the same bytes as arrays uploaded at once
        BiomeLayerArrays at_once, in_pieces;
        int biome = -1; const BiomeLayerSet* a = nullptr;
        for (int b = 0; b < n && !a; ++b) { a = at_once.Acquire(b, 1); if (a) biome = b; }
        ASSERT_NE(a, nullptr);
        in_pieces.Request(biome, 0);
        const BiomeLayerSet* p = nullptr;
        for (int i = 0; i < 1000 && !p; ++i) { SDL_Delay(10); in_pieces.Poll(1); p = in_pieces.Peek(biome, 1, 0); }
        ASSERT_NE(p, nullptr);
        SDL_GPUDevice* dev = GpuDevice::Get().SDLDevice();
        auto read = [&](SDL_GPUTexture* tex, int w, int h, int layer, int mip) {
            const Uint32 mw = (Uint32)(w >> mip), mh = (Uint32)(h >> mip), bytes = mw * mh / 2;   // the leading half of the level: all of a BC1 one
            SDL_GPUTransferBufferCreateInfo bi{}; bi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD; bi.size = mw * mh;
            SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(dev, &bi);
            SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(dev);
            SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
            SDL_GPUTextureRegion src{}; src.texture = tex; src.layer = (Uint32)layer; src.mip_level = (Uint32)mip; src.w = mw; src.h = mh; src.d = 1;
            SDL_GPUTextureTransferInfo dst{}; dst.transfer_buffer = tb; dst.pixels_per_row = mw; dst.rows_per_layer = mh;
            SDL_DownloadFromGPUTexture(cp, &src, &dst);
            SDL_EndGPUCopyPass(cp);
            SDL_GPUFence* f = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
            SDL_WaitForGPUFences(dev, true, &f, 1); SDL_ReleaseGPUFence(dev, f);
            const char* m = static_cast<const char*>(SDL_MapGPUTransferBuffer(dev, tb, false));
            std::string out(m, m + bytes);
            SDL_UnmapGPUTransferBuffer(dev, tb); SDL_ReleaseGPUTransferBuffer(dev, tb);
            return out;
        };
        ASSERT_EQ(a->diffuse.Width(), p->diffuse.Width());
        for (int layer = 0; layer < 6; ++layer)
            for (int mip : { 0, 1, 4 }) {
                EXPECT_EQ(read(a->diffuse.SDLTexture(), a->diffuse.Width(), a->diffuse.Height(), layer, mip), read(p->diffuse.SDLTexture(), p->diffuse.Width(), p->diffuse.Height(), layer, mip)) << "diffuse layer " << layer << " mip " << mip;
                EXPECT_EQ(read(a->normal.SDLTexture(), a->normal.Width(), a->normal.Height(), layer, mip), read(p->normal.SDLTexture(), p->normal.Width(), p->normal.Height(), layer, mip)) << "normal layer " << layer << " mip " << mip;
            }
    }
    SDL_DestroyWindow(win); SDL_QuitSubSystem(SDL_INIT_VIDEO);
}
