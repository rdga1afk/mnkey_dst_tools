// NavWorld::FindPath on the install's navigation tiles, two faults the AI slice's walk run found: a lower polygon beside the goal was taken for the goal
// (a «complete» path ending up to 20 m off), and a way back of 1.3 km came out partial for lack of search nodes. Needs KENSHI_DIR.
#include <gtest/gtest.h>
#include <chrono>
#include <cmath>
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
}  // namespace
