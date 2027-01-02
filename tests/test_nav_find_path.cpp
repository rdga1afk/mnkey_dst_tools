// NavWorld::FindPath on the install's navigation tiles, two faults the AI slice's walk run found: a lower polygon beside the goal was taken for the goal
// (a «complete» path ending up to 20 m off), and a way back of 1.3 km came out partial for lack of search nodes. Needs KENSHI_DIR.
#include <gtest/gtest.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <monkey_dust/nav/nav_world.h>

namespace {
using md::nav::NavWorld;

class NavFindPath : public ::testing::Test {
protected:
    void SetUp() override {
        const char* dir = std::getenv("KENSHI_DIR");
        if (!dir || !*dir) GTEST_SKIP() << "needs KENSHI_DIR";
        NavWorld::Get().SetEnabled(true, dir);
    }
    void TearDown() override { NavWorld::Get().SetEnabled(false, std::string()); }
    // the tiles around a point, all of them in
    static void Load(float x, float z) {
        for (int i = 0; i < 60000; ++i) {
            NavWorld::Get().Tick(x, z);
            if (i > 10 && NavWorld::Get().GetStats().tiles_requested == 0) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ADD_FAILURE() << "tiles did not arrive";
    }
    static void ExpectReaches(float ax, float az, float bx, float bz) {
        static float pts[256 * 3];
        int n = 0; bool complete = false, busy = true;
        bool found = false;
        for (int i = 0; i < 1000 && busy; ++i) {
            found = NavWorld::Get().FindPath(ax, az, bx, bz, pts, 256, &n, &complete, &busy);
            if (busy) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_TRUE(found);
        EXPECT_TRUE(complete);
        ASSERT_GT(n, 0); ASSERT_LT(n, 256);
        EXPECT_LT(std::hypot(pts[(n - 1) * 3] - bx, pts[(n - 1) * 3 + 2] - bz), 0.5f) << "the path ends beside the goal";
    }
};

TEST_F(NavFindPath, EndsAtTheGoalNotOnLowerGroundBesideIt) {
    Load(9676.8f, 15206.4f);
    ExpectReaches(9676.8f, 15206.4f, 9666.0f, 15220.9f);
}

TEST_F(NavFindPath, FindsTheWayBackOver1300Metres) {
    Load(9693.0f, 15211.6f);
    Load(10245.0f, 15692.0f);
    Load(10802.6f, 15998.5f);
    ExpectReaches(10802.6f, 15998.5f, 9693.0f, 15211.6f);
}

struct Path { float pts[256 * 3]; int n = 0; bool complete = false, found = false; };
// the search in parts, `steps` a tick, until it answers; false = it never did
bool Sliced(const float (&e)[4], int steps, Path& out, int* ticks) {
    bool busy = true;
    for (*ticks = 0; *ticks < 100000 && busy; ++*ticks) {
        NavWorld::Get().NewPathTick(steps);
        out.found = NavWorld::Get().FindPathSliced(e[0], e[1], e[2], e[3], out.pts, 256, &out.n, &out.complete, &busy);
    }
    return !busy;
}
void ExpectSame(const Path& a, const Path& b) {
    ASSERT_EQ(a.found, b.found); ASSERT_EQ(a.n, b.n); EXPECT_EQ(a.complete, b.complete);
    for (int i = 0; i < a.n * 3; ++i) ASSERT_EQ(a.pts[i], b.pts[i]) << "point " << i / 3;
}

TEST_F(NavFindPath, InPartsGivesTheSamePathAsAtOnceInTheSameTicksEveryTime) {
    Load(9693.0f, 15211.6f);
    Load(10245.0f, 15692.0f);
    Load(10802.6f, 15998.5f);
    const float ends[2][4] = {{10802.6f, 15998.5f, 9693.0f, 15211.6f}, {9676.8f, 15206.4f, 9666.0f, 15220.9f}};
    static Path whole[2], part, again;
    for (int k = 0; k < 2; ++k) {
        bool busy = false;
        whole[k].found = NavWorld::Get().FindPath(ends[k][0], ends[k][1], ends[k][2], ends[k][3], whole[k].pts, 256, &whole[k].n, &whole[k].complete, &busy);
        ASSERT_FALSE(busy); ASSERT_TRUE(whole[k].found);
    }
    for (const int steps : {7, 512, 1000000}) {
        for (int k = 0; k < 2; ++k) {
            int t1 = 0, t2 = 0;
            const long before = NavWorld::Get().PathSteps();
            ASSERT_TRUE(Sliced(ends[k], steps, part, &t1));
            const long used = NavWorld::Get().PathSteps() - before;
            ASSERT_TRUE(Sliced(ends[k], steps, again, &t2));
            ExpectSame(whole[k], part); ExpectSame(part, again);
            EXPECT_EQ(t1, t2);
            EXPECT_LE(used, (long)t1 * steps);
            std::printf("[sliced] pair %d, %d steps a tick: %ld search steps, %d ticks\n", k, steps, used, t1);
        }
    }
}

TEST_F(NavFindPath, InPartsServesTwoAskersAndDropsTheOneWhoStopsAsking) {
    Load(9693.0f, 15211.6f);
    Load(10245.0f, 15692.0f);
    Load(10802.6f, 15998.5f);
    const float far_way[4] = {10802.6f, 15998.5f, 9693.0f, 15211.6f}, near_way[4] = {9676.8f, 15206.4f, 9666.0f, 15220.9f};
    static Path a, b;
    auto ask = [](const float (&e)[4], Path& p) {
        bool busy = false;
        p.found = NavWorld::Get().FindPathSliced(e[0], e[1], e[2], e[3], p.pts, 256, &p.n, &p.complete, &busy);
        return busy;
    };
    bool busy_a = true, busy_b = true;
    for (int t = 0; t < 100000 && (busy_a || busy_b); ++t) {
        NavWorld::Get().NewPathTick(64);
        if (busy_a) busy_a = ask(far_way, a);
        if (busy_b) { busy_b = ask(near_way, b); EXPECT_TRUE(!busy_a || busy_b) << "the later asker does not overtake"; }
    }
    EXPECT_TRUE(a.found); EXPECT_TRUE(b.found);
    // the first asker gives up after one tick: the second is served
    NavWorld::Get().NewPathTick(1);
    EXPECT_TRUE(ask(far_way, a));
    busy_b = true;
    int t = 0;
    for (; t < 100000 && busy_b; ++t) { NavWorld::Get().NewPathTick(64); busy_b = ask(near_way, b); }
    EXPECT_FALSE(busy_b); EXPECT_TRUE(b.found);
}
}  // namespace
