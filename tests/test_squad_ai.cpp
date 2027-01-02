// The chain on a squad character (tools/game/src/ai/squad_ai.h): a move order is walked and ends; an unreachable one ends in a stable state; two replays give one hash.
#include <gtest/gtest.h>
#include <memory>
#include "../game/src/ai/squad_ai.h"

namespace {
using md::ai::SquadAi;
using md::world::SliceSquad;

int Straight(void* ctx, const float* from, const float* to, float (*out)[3], int, bool& busy, md::ai::PathEnd& end) {
    busy = false;
    const float* reach = static_cast<const float*>(ctx);   // the path ends at x <= *reach
    out[0][0] = to[0] < *reach ? to[0] : *reach; out[0][1] = to[1]; out[0][2] = to[2];
    (void)from;
    end = out[0][0] < to[0] ? md::ai::PathEnd::kShort : md::ai::PathEnd::kGoal;
    return 1;
}
struct Parts { int asked = 0; md::ai::PathEnd end = md::ai::PathEnd::kCut; };
int TenMetres(void* ctx, const float* from, const float* to, float (*out)[3], int, bool& busy, md::ai::PathEnd& end) {   // a path of at most 10 m along x
    Parts& p = *static_cast<Parts*>(ctx);
    busy = ++p.asked % 3 == 0;   // now and then the ground is not ready
    if (busy) return 0;
    const bool far = to[0] - from[0] > 10.f;
    out[0][0] = far ? from[0] + 10.f : to[0]; out[0][1] = to[1]; out[0][2] = to[2];
    end = far ? p.end : md::ai::PathEnd::kGoal;
    return 1;
}
struct Slow { int wait = 30, left = 30, answers = 0; };
int SlowSearch(void* ctx, const float* from, const float* to, float (*out)[3], int, bool& busy, md::ai::PathEnd& end) {   // every path takes 30 asks
    Slow& s = *static_cast<Slow*>(ctx);
    busy = --s.left > 0;
    if (busy) return 0;
    s.left = s.wait; ++s.answers;
    const bool far = to[0] - from[0] > 10.f;
    out[0][0] = far ? from[0] + 10.f : to[0]; out[0][1] = to[1]; out[0][2] = to[2];
    end = far ? md::ai::PathEnd::kCut : md::ai::PathEnd::kGoal;
    return 1;
}
int NoWay(void*, const float*, const float*, float (*)[3], int, bool& busy, md::ai::PathEnd&) { busy = false; return 0; }

struct Rig {
    std::unique_ptr<SquadAi> ai = std::make_unique<SquadAi>();
    SliceSquad squad;
    float reach = 1e9f;
    md::ai::PathFn path;
    Rig() {
        squad.Add(100.f, 5.f, 200.f);
        ai->origin_x = 9000.f; ai->origin_z = 15000.f;
        path.ctx = &reach; path.find = Straight;
    }
    void Run(int ticks) { for (int t = 0; t < ticks; ++t) { ai->Tick(squad, path); md::world::SliceTick(squad, 0.1f); ai->AfterStep(squad, 0.1f); } }
    void Order(float x, float z, bool queue = false) { const float p[3] = { x + ai->origin_x, 5.f, z + ai->origin_z }; ai->OrderMove(0, p, false, queue); }
    void ExpectIdle() {
        EXPECT_EQ(ai->Tasks(0).orders.Count(), 0);
        EXPECT_FALSE(ai->Tasks(0).HasTask());
        EXPECT_FALSE(squad.c[0].moving);
    }
};

TEST(SquadAi, OrderIsWalkedAndEnds) {
    Rig r;
    r.Order(130.f, 200.f);
    r.Run(2);
    ASSERT_TRUE(r.ai->Tasks(0).HasTask());
    EXPECT_EQ(r.ai->Tasks(0).Task().type, md::ai::kOrderMove);
    EXPECT_TRUE(r.squad.c[0].moving);
    r.Run(20);
    EXPECT_TRUE(r.ai->Walking(0).moving);
    EXPECT_GT(r.ai->Walking(0).speed, 10.f);                              // units a second: more than 1 m/s
    EXPECT_LE(r.ai->Walking(0).speed, r.squad.c[0].cap * 1.001f);
    EXPECT_GT(r.ai->Walking(0).facing.x, 0.99f);                          // the goal lies along +x
    r.Run(400);
    r.ExpectIdle();
    EXPECT_FALSE(r.ai->Walking(0).moving);
    EXPECT_EQ(r.ai->Walking(0).speed, 0.f);
    EXPECT_FALSE(r.ai->Move(0).Stopped());   // a walk that ended well does not read as «no way»
    EXPECT_NEAR(r.squad.c[0].pos[0], 130.f, 1.2f);
    EXPECT_LT(r.squad.c[0].pos[0], 129.5f);   // ended by «is at the location» (12 units), not at the end of the path (0.3 m)
    EXPECT_EQ(r.ai->Tasks(0).TaskSerial(), 1);
    char text[2048];
    const int n = r.ai->Describe(r.squad, 0, text, sizeof text);
    EXPECT_GT(n, 0);
    EXPECT_LE(n, 1024) << text;
}

TEST(SquadAi, QueuedOrderFollows) {
    Rig r;
    r.Order(120.f, 200.f);
    r.Order(120.f, 230.f, true);
    r.Run(600);
    r.ExpectIdle();
    EXPECT_NEAR(r.squad.c[0].pos[2], 230.f, 1.2f);
    EXPECT_EQ(r.ai->Tasks(0).TaskSerial(), 2);
}

TEST(SquadAi, PathEndingShortEndsTheOrder) {
    Rig r;
    r.reach = 110.f;
    r.Order(160.f, 200.f);
    r.Run(600);
    r.ExpectIdle();
    EXPECT_NEAR(r.squad.c[0].pos[0], 110.f, 0.5f);
}

TEST(SquadAi, PathInPartsReachesTheGoal) {
    for (const md::ai::PathEnd end : { md::ai::PathEnd::kCut, md::ai::PathEnd::kShort }) {
        Rig r;
        Parts parts; parts.end = end;
        r.path.ctx = &parts; r.path.find = TenMetres;
        r.Order(175.f, 200.f);
        r.Run(800);
        r.ExpectIdle();
        EXPECT_NEAR(r.squad.c[0].pos[0], 175.f, 1.2f);
        EXPECT_GE(parts.asked, 8);
        EXPECT_EQ(r.ai->Tasks(0).TaskSerial(), 1);
    }
}

TEST(SquadAi, PathSearchOverManyTicksIsWaitedFor) {   // the search runs in parts: the character stands, asks every tick and then walks
    Rig r;
    Slow slow;
    r.path.ctx = &slow; r.path.find = SlowSearch;
    r.Order(130.f, 200.f);
    r.Run(10);
    EXPECT_FALSE(r.squad.c[0].moving);
    EXPECT_EQ(r.ai->Tasks(0).orders.Count(), 1);
    EXPECT_FALSE(r.ai->Move(0).Stopped());
    r.Run(600);
    r.ExpectIdle();
    EXPECT_NEAR(r.squad.c[0].pos[0], 130.f, 1.2f);
    EXPECT_EQ(slow.answers, 3);
}

TEST(SquadAi, NoPathEndsTheOrder) {
    Rig r;
    r.path.find = NoWay;
    r.Order(160.f, 200.f);
    r.Run(100);
    r.ExpectIdle();
    EXPECT_NEAR(r.squad.c[0].pos[0], 100.f, 0.01f);
    EXPECT_LE(r.ai->Tasks(0).TaskSerial(), 1);
}

TEST(SquadAi, ReplayGivesTheSameHash) {
    uint64_t h[3];
    for (uint64_t& out : h) {
        Rig r;
        r.Order(140.f, 210.f);
        r.Run(57);
        out = r.ai->Hash(1469598103934665603ull);
    }
    EXPECT_EQ(h[0], h[1]);
    EXPECT_EQ(h[0], h[2]);
    Rig idle;
    EXPECT_EQ(idle.ai->Hash(1469598103934665603ull), 1469598103934665603ull);
}
}  // namespace
