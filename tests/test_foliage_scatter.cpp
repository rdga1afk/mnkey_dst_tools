// Foliage scatter (#120): the random-number generator against the reference generator, and the Hub's MEDIUM meshes of the C++ port against the python stand-in tool
// (tests/data/hub_spike/hub_medium.txt, private/md_foliage_place.py: the later file wins a reference value, cluster counts are ints, float32 cell maths). The second test needs KENSHI_DIR; run from the repo root.
#include <gtest/gtest.h>
#include <monkey_dust/io/kenshi_dir.h>
#include <monkey_dust/world/foliage_scatter.h>
#include <monkey_dust/io/dds_decode.h>
#include <set>
#include <map>
#include <tuple>
#include <iterator>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>

using namespace md::world;

TEST(FoliageScatter, MtMatchesReferenceGenerator) {
    Mt mt(5489);
    EXPECT_EQ(mt.NextU32(), 3499211612u);
    EXPECT_EQ(mt.NextU32(), 581869302u);
    Mt a(123456789u); std::mt19937 b(123456789u);
    for (int i = 0; i < 3000; ++i) ASSERT_EQ(a.NextU32(), b()) << i;
}

TEST(FoliageScatter, RangeAndIntFollowTheExeFormulas) {
    Mt a(42), b(42);
    for (int i = 0; i < 200; ++i) {   // F041815: a + (b - a) x u / 2^32 in double, then float
        const double u = (double)b.NextU32();
        EXPECT_EQ(a.Range(-1.f, 1.f), (float)(u * (1.0 / 4294967296.0) * (double)(1.f - -1.f) + (double)-1.f));
    }
    Mt c(7), d(7);
    for (int i = 0; i < 200; ++i) {   // F041775: outputs masked to n's bits until one is not above n
        const uint32_t n = 5 + (uint32_t)i;
        uint32_t m = (n >> 1) | n; m |= m >> 2; m |= m >> 4; m |= m >> 8; m |= m >> 16;
        uint32_t v; do { v = d.NextU32() & m; } while (v > n);
        EXPECT_EQ(c.Int(n), v);
    }
    EXPECT_EQ(ParseIntOgre("3606-Newwworld.mod"), 3606);
    EXPECT_EQ(ParseIntOgre("abc"), 0);
}

TEST(FoliageScatter, HubMediumMatchesPythonStandIn) {
    const char* kd = std::getenv("KENSHI_DIR");
    if (!kd || !*kd) GTEST_SKIP() << "KENSHI_DIR not set";
    md::fcs::Install inst(kd); md::fcs::LoadOrder order; md::fcs::Error e; md::fcs::GameDataContainer data;
    data.replace_reference_lists = false;
    ASSERT_TRUE(inst.LoadOrderFor(order, e) && data.Load(order, e)) << e.Message();
    Foliage f = LoadFoliage(data);
    std::vector<Town> towns;
    { std::ifstream tf("tests/data/hub_spike/hub_towns.txt"); std::string l; while (std::getline(tf, l)) { if (l.empty() || l[0] == '#') continue; std::istringstream is(l); Town t; if (is >> t.x >> t.z >> t.no_foliage >> t.kind) towns.push_back(t); } }
    ASSERT_GT(towns.size(), 100u);
    const double cxu = 9647.7 * 10 - 147456, czu = 15038.8 * 10 - 147456, ru = 1000.0;   // 100 m round the Hub
    const std::vector<int> hub_biomes = { 0xff2828 };   // Swampfeeder Canyon: the one biome the python stand-in knows
    std::vector<Placed> got;
    for (int zz = 32; zz <= 32; ++zz)
        for (int zx = 20; zx <= 21; ++zx) {
            std::vector<Placed> z; std::string err;
            ASSERT_TRUE(ScatterZone(kd, f, zx, zz, 1, towns, z, err, &hub_biomes)) << err;
            for (const Placed& p : z) if (((double)p.x - cxu) * ((double)p.x - cxu) + ((double)p.z - czu) * ((double)p.z - czu) <= ru * ru) got.push_back(p);
        }
    struct Row { std::string mesh; double x, y, z, s; };
    std::vector<Row> want;
    { std::ifstream wf("tests/data/hub_spike/hub_medium.txt"); std::string l; while (std::getline(wf, l)) { std::istringstream is(l); Row r; std::string qw, q0, qy, q1, tex, flag; if (is >> r.mesh >> r.x >> r.y >> r.z >> r.s >> qw >> q0 >> qy >> q1 >> tex >> flag && flag == "0") want.push_back(r); } }
    ASSERT_EQ(got.size(), want.size());
    size_t bad = 0;
    for (size_t i = 0; i < got.size(); ++i) {
        std::string m = f.meshes[got[i].mesh].mesh; for (char& c : m) if (c == '\\') c = '/';
        const double x = (got[i].x + 147456.0) / 10.0, y = got[i].y / 10.0, z = (got[i].z + 147456.0) / 10.0;
        if (m != want[i].mesh || std::fabs(x - want[i].x) > 0.02 || std::fabs(y - want[i].y) > 0.02 || std::fabs(z - want[i].z) > 0.02 || std::fabs(got[i].scale - want[i].s) > 0.002) { if (bad++ < 5) ADD_FAILURE() << i << " " << m << " " << x << " " << y << " " << z << " " << got[i].scale << " vs " << want[i].mesh << " " << want[i].x << " " << want[i].y << " " << want[i].z << " " << want[i].s; }
    }
    EXPECT_EQ(bad, 0u);
}

TEST(FoliageScatter, TownsMatchTheStandInList) {
    const char* kd = std::getenv("KENSHI_DIR");
    if (!kd || !*kd || !std::filesystem::exists(std::string(kd) + "/data/gamedata.base")) GTEST_SKIP() << "needs a Kenshi install (KENSHI_DIR), run from the repo root";
    md::fcs::Install inst(kd); md::fcs::LoadOrder order; md::fcs::Error e; md::fcs::GameDataContainer data;
    ASSERT_TRUE(inst.LoadOrderFor(order, e) && data.Load(order, e)) << e.Message();
    std::vector<Town> got, want; std::string err;
    ASSERT_TRUE(LoadTowns(kd, data, got, err)) << err;
    std::ifstream tf("tests/data/hub_spike/hub_towns.txt"); std::string l;
    while (std::getline(tf, l)) { if (l.empty() || l[0] == '#') continue; std::istringstream is(l); Town t; if (is >> t.x >> t.z >> t.no_foliage >> t.kind) want.push_back(t); }
    ASSERT_EQ(got.size(), want.size());
    for (size_t i = 0; i < got.size(); ++i) { EXPECT_EQ(got[i].x, want[i].x) << i; EXPECT_EQ(got[i].z, want[i].z) << i; EXPECT_EQ(got[i].no_foliage, want[i].no_foliage) << i; EXPECT_EQ(got[i].kind, want[i].kind) << i; }
}

TEST(FoliageScatter, GrassBladesOfTheHubCircle) {
    const char* kd = std::getenv("KENSHI_DIR");
    if (!kd || !*kd || !std::filesystem::exists(std::string(kd) + "/data/gamedata.base")) GTEST_SKIP() << "needs a Kenshi install (KENSHI_DIR), run from the repo root";
    md::fcs::Install inst(kd); md::fcs::LoadOrder order; md::fcs::Error e; md::fcs::GameDataContainer data;
    ASSERT_TRUE(inst.LoadOrderFor(order, e) && data.Load(order, e)) << e.Message();
    Foliage f = LoadFoliage(data);
    std::vector<Blade> b; std::string err;
    const float cx = (float)(9647.7 * 10 - 147456), cz = (float)(15038.8 * 10 - 147456);
    ASSERT_TRUE(ScatterGrass(kd, f, cx, cz, 500.f, 1.f, 1u, 100000, b, err)) << err;
    printf("[Grass] older scatter, hub 50 m circle: %zu blades\n", b.size());
    // the python stand-in (private/md_hub_grass.py, tests/data/hub_spike/hub_grass.txt) keeps 1418 blades in the same 50 m circle
    EXPECT_GT(b.size(), 700u); EXPECT_LT(b.size(), 2800u);
    for (const Blade& x : b) { const float dx = x.x - cx, dz = x.z - cz; ASSERT_LE(dx * dx + dz * dz, 500.f * 500.f * 1.0001f); ASSERT_GT(x.size, 0.f); }
}

// A4 worst-case suite (#203): the zones with the most MEDIUM foliage places (every 2nd zone each way); writes MD_FOLIAGE_RANK=<file> (TSV: zone x, zone z, places, mean world x, z in metres). Skipped unless set.
TEST(FoliageScatter, RankZonesByMediumPlaces) {
    const char* kd = std::getenv("KENSHI_DIR"); const char* out = std::getenv("MD_FOLIAGE_RANK");
    if (!kd || !*kd || !out) GTEST_SKIP() << "KENSHI_DIR / MD_FOLIAGE_RANK not set";
    md::fcs::Install inst(kd); md::fcs::LoadOrder order; md::fcs::Error fe;
    ASSERT_TRUE(inst.LoadOrderFor(order, fe)) << fe.Message();
    md::fcs::GameDataContainer data; data.replace_reference_lists = true;
    ASSERT_TRUE(data.Load(order, fe)) << fe.Message();
    Foliage f = LoadFoliage(data); std::vector<Town> towns; std::string err;
    ASSERT_TRUE(LoadTowns(kd, data, towns, err)) << err;
    struct Z { int x, z; size_t n; double mx, mz; };
    std::vector<Z> zs;
    for (int zz = 0; zz < 64; zz += 2) for (int zx = 0; zx < 64; zx += 2) {
        std::vector<Placed> pl;
        if (!ScatterZone(kd, f, zx, zz, 1, towns, pl, err)) continue;
        double sx = 0, sz = 0; for (const Placed& p : pl) { sx += (p.x + 147456.0) / 10.0; sz += (p.z + 147456.0) / 10.0; }
        zs.push_back({ zx, zz, pl.size(), pl.empty() ? 0 : sx / pl.size(), pl.empty() ? 0 : sz / pl.size() });
    }
    std::sort(zs.begin(), zs.end(), [](const Z& a, const Z& b) { return a.n > b.n; });
    FILE* o = fopen(out, "w"); ASSERT_TRUE(o != nullptr);
    for (size_t i = 0; i < zs.size() && i < 15; ++i) fprintf(o, "%d\t%d\t%zu\t%.1f\t%.1f\n", zs[i].x, zs[i].z, zs[i].n, zs[i].mx, zs[i].mz);
    fclose(o);
}

TEST(FoliageScatter, DumpMeshMaterialTypes) {   // #205: which foliage records are FOLIAGE-mode (4), TERRAIN-mode (2) or other, and whether a leaves mesh exists
    const char* kd = std::getenv("KENSHI_DIR"); const char* out = std::getenv("MD_FOLIAGE_DUMP");
    if (!kd || !*kd || !out) GTEST_SKIP() << "KENSHI_DIR / MD_FOLIAGE_DUMP not set";
    md::fcs::Install inst(kd); md::fcs::LoadOrder order; md::fcs::Error fe;
    ASSERT_TRUE(inst.LoadOrderFor(order, fe)) << fe.Message();
    md::fcs::GameDataContainer data; data.replace_reference_lists = true;
    ASSERT_TRUE(data.Load(order, fe)) << fe.Message();
    Foliage f = LoadFoliage(data);
    FILE* o = fopen(out, "w"); ASSERT_TRUE(o != nullptr);
    for (const FoliageMesh& m : f.meshes) fprintf(o, "%d\t%s\t%s\t%s\t%s\n", m.material_type, m.record.c_str(), m.mesh.c_str(), m.leaves_mesh.c_str(), m.texture.c_str());
    fclose(o);
}

// The exe's page pager (ScatterGrassPages) on the hub circle: the same coverage band as the older scatter, nothing beyond the range.
TEST(FoliageScatter, GrassPagesOfTheHubCircle) {
    const char* kd = std::getenv("KENSHI_DIR");
    if (!kd || !*kd || !std::filesystem::exists(std::string(kd) + "/data/gamedata.base")) GTEST_SKIP() << "needs a Kenshi install (KENSHI_DIR), run from the repo root";
    md::fcs::Install inst(kd); md::fcs::LoadOrder order; md::fcs::Error e; md::fcs::GameDataContainer data;
    ASSERT_TRUE(inst.LoadOrderFor(order, e) && data.Load(order, e)) << e.Message();
    Foliage f = LoadFoliage(data);
    std::vector<Blade> b; std::string err;
    const float cx = (float)(9647.7 * 10 - 147456), cz = (float)(15038.8 * 10 - 147456);
    ASSERT_TRUE(ScatterGrassPages(kd, f, cx, cz, 1.f, 1.f, 1000000, b, err)) << err;
    size_t near50 = 0; for (const Blade& x : b) { const float dx = x.x - cx, dz = x.z - cz; if (dx * dx + dz * dz <= 500.f * 500.f) ++near50; }
    double exp_total = 0, exp_near = 0; ASSERT_TRUE(ExpectedGrassPages(kd, f, cx, cz, 1.f, 1.f, 500.f, &exp_total, &exp_near, err)) << err;
    printf("[GrassPages] hub, grass range 1: %zu blades (expected %.0f), %zu within 50 m (expected %.0f; older scatter: ~1418)\n", b.size(), exp_total, near50, exp_near);
    EXPECT_NEAR((double)b.size(), exp_total, 4.0 * std::sqrt(exp_total));
    EXPECT_NEAR((double)near50, exp_near, 4.0 * std::sqrt(exp_near));
    EXPECT_GT(b.size(), 300u);
    for (const Blade& x : b) { const float dx = x.x - cx, dz = x.z - cz; ASSERT_LE(dx * dx + dz * dz, 8000.f * 8000.f * 1.0001f); ASSERT_GT(x.size, 0.f); }
    size_t tinted = 0; for (const Blade& x : b) tinted += x.colour != 0xFFFFFFFFu;   // every layer has a colour map: the blades carry its colour
    printf("[GrassPages] %zu of %zu blades with a colour-map colour\n", tinted, b.size());
    EXPECT_GT(tinted, b.size() * 9 / 10);
}

// A page keeps its blades: the original fills a page when it is loaded and keeps it until unload (GrassLoader::loadPage / unloadPage).
// The mesh is made again each time the camera has moved 12 m, so the same page must give the same blades whatever was built before.
TEST(FoliageScatter, GrassPagesAreStableAsTheCameraMoves) {
    const char* kd = std::getenv("KENSHI_DIR");
    if (!kd || !*kd || !std::filesystem::exists(std::string(kd) + "/data/gamedata.base")) GTEST_SKIP() << "needs a Kenshi install (KENSHI_DIR), run from the repo root";
    md::fcs::Install inst(kd); md::fcs::LoadOrder order; md::fcs::Error e; md::fcs::GameDataContainer data;
    ASSERT_TRUE(inst.LoadOrderFor(order, e) && data.Load(order, e)) << e.Message();
    Foliage f = LoadFoliage(data);
    std::string err;
    const float cx = (float)(8034.0 * 10 - 147456), cz = (float)(13132.8 * 10 - 147456);   // the dense grass view
    std::vector<Blade> at_p, moved, again;
    ASSERT_TRUE(ScatterGrassPages(kd, f, cx, cz, 1.f, 1.f, 1000000, at_p, err)) << err;
    ASSERT_TRUE(ScatterGrassPages(kd, f, cx + 130.f, cz, 1.f, 1.f, 1000000, moved, err)) << err;
    ASSERT_TRUE(ScatterGrassPages(kd, f, cx, cz, 1.f, 1.f, 1000000, again, err)) << err;
    // every layer reaches at least 500 units, so a circle of 370 around the first centre is inside both
    auto common = [&](const std::vector<Blade>& v) {
        std::vector<std::tuple<int, float, float, float, float>> r;
        for (const Blade& x : v) { const float dx = x.x - cx, dz = x.z - cz; if (dx * dx + dz * dz <= 370.f * 370.f) r.emplace_back(x.grass, x.x, x.z, x.size, x.yaw); }
        std::sort(r.begin(), r.end()); return r;
    };
    const auto a = common(at_p), b = common(moved), c = common(again);
    ASSERT_GT(a.size(), 1000u);
    EXPECT_TRUE(a == b) << a.size() << " blades at the first centre, " << b.size() << " of the same circle after 13 m";
    EXPECT_TRUE(a == c) << "the same centre again";
    // no repeated pattern: the positions of a page, taken relative to its corner, do not come back in the neighbouring page
    std::map<std::pair<int, int>, std::vector<std::pair<int, int>>> pages;
    for (const Blade& x : at_p) { const int px = (int)std::floor(x.x / 2304.f), pz = (int)std::floor(x.z / 2304.f); pages[{px, pz}].emplace_back((int)((x.x - px * 2304.f) * 20.f), (int)((x.z - pz * 2304.f) * 20.f)); }
    size_t compared = 0, equal = 0;
    for (auto& [key, v] : pages) {
        std::sort(v.begin(), v.end());
        for (const auto& nb : { std::make_pair(key.first + 1, key.second), std::make_pair(key.first, key.second + 1) }) {
            const auto it = pages.find(nb); if (it == pages.end()) continue;
            std::vector<std::pair<int, int>> w = it->second; std::sort(w.begin(), w.end());
            std::vector<std::pair<int, int>> both; std::set_intersection(v.begin(), v.end(), w.begin(), w.end(), std::back_inserter(both));
            compared += std::min(v.size(), w.size()); equal += both.size();
        }
    }
    printf("[GrassPages] common circle %zu blades; %zu pages, equal relative positions between neighbours %zu of %zu\n", a.size(), pages.size(), equal, compared);
    ASSERT_GT(compared, 1000u);
    EXPECT_LT((double)equal, 0.01 * (double)compared);
}

// Finds the grassiest 50 m circles near the hub for the A4 grass measurement (the expected count of the exe pager at zone centres); prints only. Skipped unless MD_GRASS_SCAN is set.
TEST(FoliageScatter, ScanGrassyCircles) {
    const char* kd = std::getenv("KENSHI_DIR");
    if (!kd || !*kd || !std::getenv("MD_GRASS_SCAN")) GTEST_SKIP() << "KENSHI_DIR / MD_GRASS_SCAN not set";
    md::fcs::Install inst(kd); md::fcs::LoadOrder order; md::fcs::Error e; md::fcs::GameDataContainer data;
    ASSERT_TRUE(inst.LoadOrderFor(order, e) && data.Load(order, e)) << e.Message();
    Foliage f = LoadFoliage(data); std::string err;
    for (int zz = 28; zz <= 34; ++zz) for (int zx = 17; zx <= 24; ++zx) {
        const float cx = (float)((zx - 32) * 4608 + 2304), cz = (float)((zz - 32) * 4608 + 2304);
        double t = 0, w = 0;
        if (!ExpectedGrassPages(kd, f, cx, cz, 0.2f, 1.f, 500.f, &t, &w, err)) continue;   // range 0.2: only layers within 100 / 200 / 1600 units of the zone centre
        printf("[GrassScan] zone %d %d centre m %.1f %.1f within50m %.0f\n", zx, zz, (cx + 147456.0) / 10.0, (cz + 147456.0) / 10.0, w);
    }
}

TEST(FoliageScatter, ScanGrassColourMaps) {
    const char* kd = std::getenv("KENSHI_DIR");
    if (!kd || !*kd || !std::getenv("MD_GRASS_SCAN")) GTEST_SKIP() << "KENSHI_DIR / MD_GRASS_SCAN not set";
    md::fcs::Install inst(kd); md::fcs::LoadOrder order; md::fcs::Error e; md::fcs::GameDataContainer data;
    ASSERT_TRUE(inst.LoadOrderFor(order, e) && data.Load(order, e)) << e.Message();
    Foliage f = LoadFoliage(data);
    int with = 0;
    for (const Grass& g : f.grass) {
        const md::fcs::GameData* r = data.Get(g.record);
        if (!r) continue;
        auto cm = r->files.find("color map");
        auto sp = r->files.find("grass sprite");
        const bool has = cm != r->files.end() && !cm->second.empty();
        with += has;
        printf("[GrassColour] %s sprite=%s colormap=%s\n", r->string_id.c_str(), sp == r->files.end() ? "-" : sp->second.c_str(), has ? cm->second.c_str() : "-");
    }
    printf("[GrassColour] used by biomes: %zu records, with colour map: %d\n", f.grass.size(), with);
}

// Particle trimming of the grass sprite cards (QUEUE 9b-5, DE-293): per sprite the share of the card that stays opaque at the alpha test (0.6) and the share a convex polygon of <= 8 vertices that
// contains every opaque texel of mips 0..3 covers. Prints only. Skipped unless MD_GRASS_SCAN.
namespace {
struct P2 { double x, y; };
double Cross(P2 o, P2 a, P2 b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); }
std::vector<P2> Hull(std::vector<P2> p) {
    std::sort(p.begin(), p.end(), [](P2 a, P2 b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    p.erase(std::unique(p.begin(), p.end(), [](P2 a, P2 b) { return a.x == b.x && a.y == b.y; }), p.end());
    if (p.size() < 3) return p;
    std::vector<P2> h(2 * p.size()); size_t k = 0;
    for (size_t i = 0; i < p.size(); ++i) { while (k >= 2 && Cross(h[k - 2], h[k - 1], p[i]) <= 0) --k; h[k++] = p[i]; }
    for (size_t i = p.size() - 1, t = k + 1; i > 0; --i) { while (k >= t && Cross(h[k - 2], h[k - 1], p[i - 1]) <= 0) --k; h[k++] = p[i - 1]; }
    h.resize(k - 1); return h;
}
double Area(const std::vector<P2>& h) { double a = 0; for (size_t i = 0; i < h.size(); ++i) { const P2 &p = h[i], &q = h[(i + 1) % h.size()]; a += p.x * q.y - q.x * p.y; } return std::fabs(a) / 2; }
// Removes the vertex whose removal adds the least area, by extending the two neighbouring edges to their intersection (the result contains the input); stops at n vertices.
std::vector<P2> Simplify(std::vector<P2> h, size_t n) {
    while (h.size() > n) {
        double best = 1e30; size_t bi = 0; P2 bp{};
        for (size_t i = 0; i < h.size(); ++i) {
            const P2 a = h[(i + h.size() - 1) % h.size()], b = h[i], c = h[(i + 1) % h.size()], d = h[(i + 2) % h.size()], e = h[(i + h.size() - 2) % h.size()];
            // intersect line (e,a) with line (c,d): the new vertex replacing a, b, c is not needed; replace b by the intersection of the lines through (e,a) and (c,d)
            const double r1x = a.x - e.x, r1y = a.y - e.y, r2x = d.x - c.x, r2y = d.y - c.y, den = r1x * r2y - r1y * r2x;
            if (std::fabs(den) < 1e-12) continue;
            const double t = ((c.x - a.x) * r2y - (c.y - a.y) * r2x) / den; const P2 x{ a.x + t * r1x, a.y + t * r1y };
            std::vector<P2> g; for (size_t j = 0; j < h.size(); ++j) if (j != i && j != (i + h.size() - 1) % h.size() && j != (i + 1) % h.size()) g.push_back(h[j]);
            g.push_back(x); const std::vector<P2> hh = Hull(g); const double add = Area(hh) - Area(h);
            if (add < best) { best = add; bi = i; bp = x; }
        }
        if (best >= 1e30) break;
        std::vector<P2> g; for (size_t j = 0; j < h.size(); ++j) if (j != bi && j != (bi + h.size() - 1) % h.size() && j != (bi + 1) % h.size()) g.push_back(h[j]);
        g.push_back(bp); h = Hull(g);
    }
    return h;
}
}  // namespace

TEST(FoliageScatter, ScanGrassSpriteTrim) {
    const char* kd = std::getenv("KENSHI_DIR");
    if (!kd || !*kd || !std::getenv("MD_GRASS_SCAN")) GTEST_SKIP() << "KENSHI_DIR / MD_GRASS_SCAN not set";
    md::fcs::Install inst(kd); md::fcs::LoadOrder order; md::fcs::Error e; md::fcs::GameDataContainer data;
    ASSERT_TRUE(inst.LoadOrderFor(order, e) && data.Load(order, e)) << e.Message();
    Foliage f = LoadFoliage(data);
    std::set<std::string> seen;
    for (const Grass& g : f.grass) {
        std::string s = g.sprite; for (char& c : s) if (c == '\\') c = '/';
        if (s.rfind("./", 0) == 0) s = s.substr(2);
        if (!seen.insert(s).second) continue;
        int w = 0, h = 0; std::vector<uint8_t> rgba;
        std::string path = std::string(kd) + "/" + s;
        if (!std::filesystem::exists(path)) { std::string lo; for (char c : path) lo += (char)std::tolower((unsigned char)c); printf("[GrassTrim] %s: missing\n", s.c_str()); continue; }
        if (!md::DecodeDdsRgba(path, w, h, rgba)) { printf("[GrassTrim] %s: undecodable\n", s.c_str()); continue; }
        std::vector<P2> pts; double opaque0 = 0;
        for (int m = 0; m < 4; ++m) {
            std::vector<uint8_t> im = rgba; int mw = w, mh = h; md::BoxDownsample(im, mw, mh, m);
            for (int y = 0; y < mh; ++y) for (int x = 0; x < mw; ++x) if (im[((size_t)y * mw + x) * 4 + 3] >= 153) {   // 0.6 * 255
                if (m == 0) ++opaque0;
                pts.push_back({ (double)x / mw, (double)y / mh }); pts.push_back({ (double)(x + 1) / mw, (double)y / mh }); pts.push_back({ (double)x / mw, (double)(y + 1) / mh }); pts.push_back({ (double)(x + 1) / mw, (double)(y + 1) / mh });
            }
        }
        if (pts.empty()) { printf("[GrassTrim] %s: no opaque texel\n", s.c_str()); continue; }
        pts.push_back({ 0.0, 0.0 }); pts.push_back({ 1.0, 0.0 });   // grass_vs sways only vertices with v == 0: the polygon keeps the card's top corners, or the shear of the blade would change
        const auto hull = Hull(pts); const auto poly = Simplify(hull, 8);
        printf("[GrassTrim] %s %dx%d: opaque %.1f%% of the card at 0.6, hull %zu verts %.1f%%, <=8 verts %.1f%% (%zu)\n", s.c_str(), w, h, 100.0 * opaque0 / ((double)w * h), hull.size(), 100.0 * Area(hull), 100.0 * Area(poly), poly.size());
    }
}

// The painted overlay of 20 zones round the Hub, byte for byte: the sums were taken from the code that computed every noise value of every pixel (before 01.01.2027).
TEST(FoliageScatter, PaintedZonesStayByteForByte) {
    const char* kd = std::getenv("KENSHI_DIR");
    if (!kd || !*kd || !std::filesystem::exists(std::string(kd) + "/data/gamedata.base")) GTEST_SKIP() << "needs a Kenshi install (KENSHI_DIR), run from the repo root";
    md::fcs::Install inst(kd); md::fcs::LoadOrder order; md::fcs::Error e; md::fcs::GameDataContainer data;
    ASSERT_TRUE(inst.LoadOrderFor(order, e) && data.Load(order, e)) << e.Message();
    Foliage f = LoadFoliage(data);
    static const uint64_t kSums[20] = { 0xae4b89c915932569ull, 0xb65ec4de961dab64ull, 0xe9200d8328b98618ull, 0xea9c2618ba7f13c5ull, 0x6bb3565c467a2f8full, 0x8700633fc19b9ceeull, 0xc8f2744b707b430full, 0x295e0abfb83d09a5ull, 0x20b7329474fdf135ull, 0x6db819393c277b3dull, 0x543154bb8f53ad8aull, 0xaa2677341900b0f6ull, 0x1013fc7afa0d56cdull, 0x8e113aa3bd194affull, 0x57e92dc48bdf504bull, 0x88b17fe5bad89de7ull, 0x3884c27890147038ull, 0x45d64102d0087608ull, 0x7f544bfbf4a5675ull, 0xfd1f775eafcf13c2ull };
    int at = 0, painted = 0;
    for (int zz = 30; zz <= 33; ++zz)
        for (int zx = 18; zx <= 22; ++zx, ++at) {
            std::vector<uint8_t> ov; std::string err;
            ASSERT_TRUE(PaintZoneOverlay(kd, f, zx, zz, ov, err)) << err;
            uint64_t h = 1469598103934665603ull; size_t green = 0;
            for (size_t i = 0; i < ov.size(); ++i) { h = (h ^ ov[i]) * 1099511628211ull; if (i % 4 == 0 && ov[i]) ++green; }
            if (green) ++painted;
            EXPECT_EQ(h, kSums[at]) << "zone " << zx << "," << zz << " sum 0x" << std::hex << h << "ull";
        }
    EXPECT_GE(painted, 10) << "zones with any painted pixel";
}

