// The road list read from the install's world file (tools/game/src/ai/road_net.h). Needs KENSHI_DIR.
#include <gtest/gtest.h>
#include <cmath>
#include <cstdlib>
#include <set>
#include "../game/src/ai/road_net.h"

namespace {
TEST(RoadNet, TheInstallWorldHasItsRoads) {
    const char* dir = std::getenv("KENSHI_DIR");
    if (!dir || !*dir) GTEST_SKIP() << "needs KENSHI_DIR";
    md::ai::RoadNet net;
    ASSERT_TRUE(net.Load(std::string(dir) + "/data/newland/leveldata/Newwworld/leveldata.level"));
    ASSERT_EQ(net.roads.size(), 2109u);
    std::set<int> junctions;
    int points = 0, off = 0, hidden = 0;
    float hub = 1e30f;
    for (const md::ai::Road& r : net.roads) {
        junctions.insert(r.start); junctions.insert(r.end);
        points += (int)r.points.size(); hidden += r.hidden;
        double len = 0.0;
        for (size_t i = 0; i < r.points.size(); ++i) {
            const md::ai::RoadPoint& p = r.points[i];
            if (i) { const md::ai::RoadPoint& q = r.points[i - 1]; len += std::hypot(std::hypot(p.pos[0] - q.pos[0], p.pos[1] - q.pos[1]), p.pos[2] - q.pos[2]); }
            hub = std::min(hub, std::hypot(p.pos[0] - 96477.f, p.pos[2] - 150388.f));
        }
        off += std::fabs(len - r.length) > 30.0;
        EXPECT_GE(r.points.back().along, 1.f);
    }
    EXPECT_EQ(junctions.size(), 1430u);
    EXPECT_EQ(points, 20944);
    EXPECT_EQ(hidden, 1391);
    EXPECT_LE(off, 21);            // the stored length is the length of the polyline, but for about one road in a hundred
    EXPECT_LT(hub, 100.f);         // a road runs through the Hub: the points are in the chain's frame
}
}  // namespace
