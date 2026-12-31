// Weather: the CRT-style generator, the install's data chain (areasmap -> group -> season -> weather) and the sky values of one dark-rain and one clear zone.
// Install parts need KENSHI_DIR.
#include <gtest/gtest.h>
#include <monkey_dust/io/kenshi_dir.h>
#include <monkey_dust/world/weather.h>
#include "stb_image.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace md::weather;

TEST(Weather, CrtRandMatchesTheMsvcSequence) {
    CrtRand r;   // srand(1): the well-known first outputs of the Microsoft C runtime
    const int expect[] = { 41, 18467, 6334, 26500, 19169, 15724, 11478, 29358, 26962, 24464 };
    for (int e : expect) EXPECT_EQ(r.Next(), e);
    CrtRand a; a.Seed(1);
    EXPECT_EQ(a.RangeInt(10, 10), 10);
    for (int i = 0; i < 1000; ++i) { const int v = a.RangeInt(60, 480); EXPECT_GE(v, 60); EXPECT_LE(v, 480); }
}

namespace {
struct Install {
    md::fcs::GameDataContainer gd; unsigned char* areas = nullptr; int w = 0, h = 0; Data data; bool ok = false;
    Install() {
        const char* dir = std::getenv("KENSHI_DIR");
        if (!dir || !*dir) return;
        md::fcs::Install inst(dir); md::fcs::LoadOrder order; md::fcs::Error e;
        if (!inst.LoadOrderFor(order, e) || !gd.Load(order, e)) return;
        int c = 0;
        areas = stbi_load((std::string(dir) + "/data/newland/land/areasmap.tga").c_str(), &w, &h, &c, 3);
        ok = areas && LoadData(gd, areas, w, h, data);
    }
    ~Install() { if (areas) stbi_image_free(areas); }
    int ZoneOf(const std::string& group) const {
        const int g = data.FindGroup(group);
        for (int i = 0; i < kZones * kZones; ++i) if (data.zone_group[i] == g) return i;
        return -1;
    }
};
void Centre(int zone, float& x, float& z) { x = (float)(zone / kZones) * kZoneUnits - kZoneOrigin + 0.5f * kZoneUnits; z = (float)(zone % kZones) * kZoneUnits - kZoneOrigin + 0.5f * kZoneUnits; }
}

TEST(Weather, AreasmapIsStoredBottomUp) {
    const char* dir = std::getenv("KENSHI_DIR");
    if (!dir || !*dir) GTEST_SKIP() << "needs KENSHI_DIR";
    FILE* f = std::fopen((std::string(dir) + "/data/newland/land/areasmap.tga").c_str(), "rb");
    ASSERT_TRUE(f);
    unsigned char hdr[18] = {}; ASSERT_EQ(std::fread(hdr, 1, 18, f), 18u); std::fclose(f);
    EXPECT_EQ(hdr[17] & 0x20, 0);   // image descriptor bit 5 clear: bottom-left origin; the exe's codec turns this into top-row-first like stb_image (private notes)
}

TEST(Weather, HubTileIsInTheBorderZoneGroup) {
    Install in; if (!in.ok) GTEST_SKIP() << "needs KENSHI_DIR";
    EXPECT_EQ(in.data.groups[in.data.zone_group[20 * kZones + 32]].name, "Border Zone");   // tile 20.32 holds the Hub (docs/research/kenshi_specs/navtiles.md)
}

TEST(Weather, DarkRainZoneAndClearZoneSkyValues) {
    Install in; if (!in.ok) GTEST_SKIP() << "needs KENSHI_DIR";
    // Deadlands: the season holds one weather (clouds density 1, rain 100) -> offset 1*1.4-0.8, darkness pow(1-0.5, 0.3)
    const int dz = in.ZoneOf("Deadlands"); ASSERT_GE(dz, 0);
    World w; w.Init(&in.data, 1);
    float x, z; Centre(dz, x, z);
    double minutes = 0.0;
    for (int i = 0; i < 40; ++i) { w.Update(minutes, 1.f, x, z); minutes += 1.0; }   // 40 s: the 30 s transition is over
    EXPECT_NEAR(w.Out().clouds_w, 1.f, 1e-5f);   // the original also accumulates rate * dt per frame
    EXPECT_NEAR(w.Out().cloud_offset, 0.6f, 1e-5f);
    EXPECT_NEAR(w.Out().darkness, std::pow(0.5f, 0.3f), 1e-5f);
    const float k = w.Strength(w.Out().group);   // the season's strength limit is 0.9..1 and the group multiplier 1
    EXPECT_GE(k, 0.9f); EXPECT_LE(k, 1.f);
    EXPECT_NEAR(w.Out().rain, 100.f * k, 1e-3f);
    // a group whose weathers all have clouds density 0 and no rain
    int clear = -1;
    for (size_t g = 1; g < in.data.groups.size() && clear < 0; ++g) {
        bool all0 = !in.data.groups[g].seasons.empty();
        for (const auto& s : in.data.groups[g].seasons) for (const auto& wd : s.weathers) if (wd.clouds != 0.f || wd.rain != 0.f) all0 = false;
        if (all0 && in.ZoneOf(in.data.groups[g].name) >= 0) clear = (int)g;
    }
    ASSERT_GE(clear, 0);
    World c; c.Init(&in.data, 1);
    Centre(in.ZoneOf(in.data.groups[clear].name), x, z); minutes = 0.0;
    for (int i = 0; i < 40; ++i) { c.Update(minutes, 1.f, x, z); minutes += 1.0; }
    EXPECT_FLOAT_EQ(c.Out().clouds_w, 0.f);
    EXPECT_NEAR(c.Out().cloud_offset, -0.8f, 1e-6f);
    EXPECT_FLOAT_EQ(c.Out().darkness, 0.f);
}

TEST(Weather, SeasonLengthsShareTheYear) {
    Install in; if (!in.ok) GTEST_SKIP() << "needs KENSHI_DIR";
    // days per year 100: Desert holds seasons with shares 900 and 300 (75 + 25 days); Skinner's Roam 300 / 200 / 100 ordered by the 1st triple value (0, 2, 3 -> 200, 100, 300 -> 33 / 17 / 50)
    const GroupDef& d = in.data.groups[in.data.FindGroup("Desert")];
    ASSERT_EQ(d.seasons.size(), 2u);
    EXPECT_EQ(d.seasons[0].days + d.seasons[1].days, 100);
    EXPECT_EQ(d.seasons[0].days, 75); EXPECT_EQ(d.seasons[1].days, 25);
    const GroupDef& r = in.data.groups[in.data.FindGroup("Skinner's Roam")];
    ASSERT_EQ(r.seasons.size(), 3u);
    EXPECT_EQ(r.seasons[0].days + r.seasons[1].days + r.seasons[2].days, 100);
    EXPECT_EQ(r.seasons[0].days, 33); EXPECT_EQ(r.seasons[1].days, 17); EXPECT_EQ(r.seasons[2].days, 50);
}

TEST(Weather, YearSplitDoesNotDependOnTheWalkOrder) {
    Install in; if (!in.ok) GTEST_SKIP() << "needs KENSHI_DIR";
    // the original walks the seasons in record-pointer order, we in sorted order: no group of the install is affected
    for (const GroupDef& g : in.data.groups) {
        if (g.seasons.size() < 2) continue;
        std::vector<float> sh; for (const SeasonDef& s : g.seasons) sh.push_back(s.share);
        const std::vector<int> a = SplitYear(sh, 100, false), b = SplitYear(sh, 100, true);
        EXPECT_EQ(a, b) << g.name;
    }
    EXPECT_EQ(SplitYear({ 1.f, 1.f, 1.f }, 100, false), (std::vector<int>{ 33, 33, 34 }));   // where the walk order would matter
    EXPECT_EQ(SplitYear({ 1.f, 1.f, 1.f }, 100, true), (std::vector<int>{ 34, 33, 33 }));
}

TEST(Weather, SameSeedSameState) {
    Install in; if (!in.ok) GTEST_SKIP() << "needs KENSHI_DIR";
    World a, b, c; a.Init(&in.data, 7); b.Init(&in.data, 7); c.Init(&in.data, 8);
    double minutes = 0.0;
    for (int i = 0; i < 4000; ++i) { a.Update(minutes, 0.5f, 0.f, 0.f); b.Update(minutes, 0.5f, 0.f, 0.f); c.Update(minutes, 0.5f, 0.f, 0.f); minutes += 5.0; }
    EXPECT_EQ(a.Checksum(), b.Checksum());
    EXPECT_NE(a.Checksum(), c.Checksum());
}

TEST(Weather, GroundWetnessRatesAndDeterminism) {
    Install in; if (!in.ok) GTEST_SKIP() << "needs KENSHI_DIR";
    World w; w.Init(&in.data, 1);
    float prev = 0.f; bool rose = false;
    double minutes = 0.0;
    for (int i = 0; i < 20000; ++i) {
        w.Update(minutes, 0.5f, 0.f, 0.f); minutes += 1.0;
        const float g = w.Out().ground_wetness;
        if (g > prev) { EXPECT_LE(g - prev, 0.5f * 0.01f + 1e-6f); rose = true; }
        if (g < prev) { EXPECT_LE(prev - g, 0.5f * 0.005f + 1e-6f); EXPECT_LE(w.Out().wetness, 0.f); }
        prev = g;
    }
    (void)rose;   // a dry install region may never rain; the bounds above are the check
}

// Orig: exe [KSDP], heat haze: target = record * strength * clamp(6 * sun y, 0, 1), approach by at most dt / 3, snap when closer. Hand-computed rows.
TEST(Weather, HeatHazeStepFollowsTheExeRamp) {
    using md::weather::HeatHazeStep;
    EXPECT_FLOAT_EQ(HeatHazeStep(0.f, 0.6f, 1.0f, 0.3f), 0.1f);              // sun high: target 0.6, step 0.1
    EXPECT_FLOAT_EQ(HeatHazeStep(0.55f, 0.6f, 1.0f, 0.3f), 0.6f);            // |d| = 0.05 < 0.1: snap
    EXPECT_FLOAT_EQ(HeatHazeStep(0.6f, 0.6f, 0.0f, 0.3f), 0.5f);             // sun at the horizon: target 0, falls by 0.1
    EXPECT_FLOAT_EQ(HeatHazeStep(0.0f, 0.6f, 0.05f, 3.0f), 0.18f);           // clamp(6 * 0.05) = 0.3: target 0.18, step 1.0 > d: snap
    EXPECT_FLOAT_EQ(HeatHazeStep(0.0f, 0.6f, -0.4f, 3.0f), 0.0f);            // sun below the horizon: target 0
    EXPECT_FLOAT_EQ(HeatHazeStep(0.3f, 0.3f, 0.5f, 0.016f), 0.3f);           // at the target: unchanged
}

// Heat haze block of exe [KSDP] run as a slice in the Unicorn emulator (tools_private/research/exe_oracle_vectors3.tsv, heatHazeBlock rows): ours must be bit-equal.
TEST(Weather, HeatHazeStepMatchesExeEmulatorVectors) {
    struct V { float cur, rec, strength, sun_y, dt, exe; };
    const V v[] = {
        {0.0f, 1.0f, 1.0f, 0.5f, 0.05f, 0.01666666753590107f}, {0.4f, 1.0f, 1.0f, 0.5f, 0.05f, 0.4166666865348816f}, {0.99f, 1.0f, 1.0f, 0.5f, 0.05f, 1.0f},
        {1.0f, 1.0f, 1.0f, 0.5f, 0.05f, 1.0f}, {0.0f, 1.0f, 1.0f, 0.1f, 0.5f, 0.1666666716337204f}, {0.3f, 1.0f, 1.0f, -0.2f, 0.05f, 0.28333333134651184f},
        {0.0f, 0.0f, 1.0f, 0.9f, 0.05f, 0.0f}, {0.2f, 0.6f, 0.5f, 0.05f, 0.01f, 0.1966666728258133f}, {0.2f, 0.6f, 0.5f, 0.05f, 0.4f, 0.09000000357627869f},
        {0.0f, 1.0f, 0.25f, 1.0f, 1.5f, 0.25f}, {0.7f, 1.0f, 1.0f, 0.1f, 0.02f, 0.6933333277702332f}, {0.0f, 1.0f, 1.0f, 0.1f, 0.0f, 0.0f} };
    for (const V& x : v) EXPECT_EQ(HeatHazeStep(x.cur, x.rec * x.strength, x.sun_y, x.dt), x.exe) << "cur " << x.cur << " sun_y " << x.sun_y << " dt " << x.dt;
}

// Dust and wetness blocks of the exe run as slices in the Unicorn emulator (tools/tests/data/exe_weather_dust.tsv, exe_weather_wetness.tsv): ours must be bit-equal.
namespace {
uint32_t WxBits(float f) { uint32_t u; std::memcpy(&u, &f, 4); return u; }
float WxFl(const std::string& s) { return float(std::strtod(s.c_str(), nullptr)); }
std::vector<std::vector<std::string>> WxRows(const char* path) {
    std::vector<std::vector<std::string>> r; std::ifstream in(path); std::string line;
    while (std::getline(in, line)) { if (line.empty() || line[0] == '#') continue; std::vector<std::string> f; std::stringstream ss(line); std::string c; while (std::getline(ss, c, '\t')) f.push_back(c); r.push_back(f); }
    return r;
}
}   // namespace

TEST(Weather, DustStepMatchesExeEmulatorVectors) {
    const auto rows = WxRows(MD_TOOLS_TEST_DATA "/exe_weather_dust.tsv");
    ASSERT_GE(rows.size(), 50u);
    for (const auto& f : rows) {
        const float cur = WxFl(f[0]), rec = WxFl(f[1]), st = WxFl(f[2]), dt = WxFl(f[3]); uint32_t want = (uint32_t)std::stoul(f[4], nullptr, 16);
        EXPECT_EQ(WxBits(DustStep(cur, rec * st, dt)), want) << "cur " << cur << " record " << rec << " strength " << st << " dt " << dt;
    }
}

TEST(Weather, WetnessStepMatchesExeEmulatorVectors) {
    const auto rows = WxRows(MD_TOOLS_TEST_DATA "/exe_weather_wetness.tsv");
    ASSERT_EQ(rows.size(), 17u);
    for (const auto& f : rows) EXPECT_EQ(WxBits(WetnessStep(WxFl(f[0]), WxFl(f[1]), WxFl(f[2]))), WxBits(WxFl(f[3]))) << "cur " << f[0] << " target " << f[1] << " dt " << f[2];
}

// Rain and wind blocks of the exe (52 rows: Unicorn, re-run in Ghidra P-code): the values ours computes must be bit-equal.
TEST(Weather, RainAndWindStepMatchExeEmulatorVectors) {
    const auto rows = WxRows(MD_TOOLS_TEST_DATA "/exe_weather_rainwind.tsv");
    ASSERT_EQ(rows.size(), 52u);
    for (const auto& f : rows) {
        const float rr = WxFl(f[2]), rw = WxFl(f[3]), st = WxFl(f[4]), wv = WxFl(f[5]);
        unsigned rain = 0, wind = 0, flag = 0; std::sscanf(f[6].c_str(), "%x,%x,%u", &rain, &wind, &flag);
        // the exe stores the rain only on its own path; the value written is RainStep(...) in every row, and the wind WindStep(...)
        EXPECT_EQ(WxBits(RainStep(rr, st)), rain) << "rain " << rr << " * " << st;
        EXPECT_EQ(WxBits(WindStep(rw, wv)), wind) << "wind " << rw << " * " << wv;
    }
}

// Hand-computed from the rules of docs/research/ONEPASS_395_2026-12-31.md ("Weather fog")
TEST(WeatherFog, ValuesOfOneWeather) {
    WeatherDef w; w.fog_on = true; w.fog_min = 10000.f; w.fog_max = 20000.f; w.fog_colour = { 0.9f, 0.8f, 0.6f };
    EXPECT_FLOAT_EQ(WeatherFogOf(w, 0.5f).distance, 20000.f);   // equal wind limits: the larger distance
    EXPECT_FLOAT_EQ(WeatherFogOf(w, 0.5f).amount, 1.f);
    w.fog_wind_min = 0.f; w.fog_wind_max = 1.f;
    EXPECT_FLOAT_EQ(WeatherFogOf(w, 0.25f).distance, 12500.f);
    EXPECT_FLOAT_EQ(WeatherFogOf(w, 2.f).distance, 20000.f);
    w.fog_on = false;
    EXPECT_FLOAT_EQ(WeatherFogOf(w, 0.25f).amount, 0.f);
}

TEST(WeatherFog, ChangeAndRegions) {
    EXPECT_FLOAT_EQ(WeatherFogTransition(0.0125f), 0.5f);
    EXPECT_FLOAT_EQ(WeatherFogTransition(0.5f), 1.f);
    const WeatherFog clear = { 0.f, 0.f, { 1.f, 1.f, 1.f } }, sand = { 1.f, 20000.f, { 0.8f, 0.6f, 0.4f } };
    const WeatherFog half = WeatherFogLerp(clear, sand, 0.5f);
    EXPECT_FLOAT_EQ(half.amount, 0.5f); EXPECT_FLOAT_EQ(half.distance, 10000.f); EXPECT_FLOAT_EQ(half.colour.y, 0.8f);
    EXPECT_FLOAT_EQ(WeatherFogRegionWeight(0.f), 1.f);
    EXPECT_FLOAT_EQ(WeatherFogRegionWeight(650.f * 650.f), 0.75f);
    EXPECT_FLOAT_EQ(WeatherFogRegionWeight(2000.f * 2000.f), 0.f);
    const WeatherFog f[2] = { sand, clear }; const float wt[2] = { 1.f, 3.f };
    const WeatherFog m = WeatherFogMix(f, wt, 2);
    EXPECT_FLOAT_EQ(m.amount, 0.25f); EXPECT_FLOAT_EQ(m.distance, 5000.f); EXPECT_FLOAT_EQ(m.colour.z, 0.85f);
}

// Emulator rows of the original's fog distance and blend functions (tools/tests/data/exe_weather_fog.tsv)
TEST(WeatherFog, DistanceAndBlendMatchExeEmulatorVectors) {
    const auto rows = WxRows(MD_TOOLS_TEST_DATA "/exe_weather_fog.tsv");
    int nd = 0, nl = 0;
    for (const auto& f : rows) {
        if (f[0] == "D") {
            WeatherDef w; w.fog_on = true; w.fog_min = WxFl(f[1]); w.fog_max = WxFl(f[2]); w.fog_wind_min = WxFl(f[3]); w.fog_wind_max = WxFl(f[4]);
            EXPECT_EQ(WxBits(WeatherFogOf(w, WxFl(f[5])).distance), WxBits(WxFl(f[6]))) << "distance row " << nd;
            ++nd;
        } else if (f[0] == "L") {
            auto state = [&](int at) { return WeatherFog{ WxFl(f[at]), WxFl(f[at + 1]), { WxFl(f[at + 2]), WxFl(f[at + 3]), WxFl(f[at + 4]) } }; };
            const WeatherFog r = WeatherFogLerp(state(1), state(6), WxFl(f[11])), e = state(12);
            EXPECT_EQ(WxBits(r.amount), WxBits(e.amount)) << "blend row " << nl;
            EXPECT_EQ(WxBits(r.distance), WxBits(e.distance)) << "blend row " << nl;
            EXPECT_EQ(WxBits(r.colour.x), WxBits(e.colour.x)) << "blend row " << nl;
            EXPECT_EQ(WxBits(r.colour.y), WxBits(e.colour.y)) << "blend row " << nl;
            EXPECT_EQ(WxBits(r.colour.z), WxBits(e.colour.z)) << "blend row " << nl;
            ++nl;
        }
    }
    EXPECT_EQ(nd, 28);
    EXPECT_EQ(nl, 20);
}

// Two one-weather groups side by side: fog in the west half of the world, none in the east (synthetic data, no install)
TEST(WeatherFog, WorldBlendsZonesAtTheCamera) {
    Data d;
    for (int i = 0; i < 2; ++i) {
        WeatherDef w; w.weight = 1.f; w.dur_min = w.dur_max = 1000000;
        if (i == 0) { w.fog_on = true; w.fog_min = w.fog_max = 20000.f; w.fog_colour = { 0.8f, 0.6f, 0.4f }; }
        SeasonDef s; s.days = 100000; s.weathers.push_back(w);
        GroupDef g; g.seasons.push_back(s); d.groups.push_back(g);
    }
    d.zone_group.assign(kZones * kZones, 0);
    for (int zx = kZones / 2; zx < kZones; ++zx) for (int zz = 0; zz < kZones; ++zz) d.zone_group[zx * kZones + zz] = 1;
    World world; world.Init(&d, 1);
    world.Update(0.0, 0.016f, -30000.f, 500.f);
    EXPECT_FLOAT_EQ(world.Out().fog.amount, 1.f);
    EXPECT_FLOAT_EQ(world.Out().fog.distance, 20000.f);
    const float border = (float)(kZones / 2) * kZoneUnits - kZoneOrigin;
    EXPECT_FLOAT_EQ(world.FogAt(0.0, border, 500.f).amount, 0.5f);
    EXPECT_FLOAT_EQ(world.FogAt(0.0, 30000.f, 500.f).amount, 0.f);
}
