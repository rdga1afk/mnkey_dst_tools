// AI slice 1, row A2: our order queue against the queues the original's install function left, case by case (private planner_vectors.py; numbers only).
#include <gtest/gtest.h>
#include "../game/src/ai/order_queue.h"

namespace {

struct P { float x, y, z; };
constexpr P P1{ 100.f, 5.f, 200.f }, P2{ -40.f, 0.f, 7.5f }, P3{ 1.f, 2.f, 3.f }, Z{ 0.f, 0.f, 0.f };
struct Op { P p; bool replace; };
struct Case { const char* name; int n_ops; Op ops[3]; int n_want; P want[3]; };

const Case kCases[] = {
    { "single",                  1, { { P1, true } },                                      1, { P1 } },
    { "order_during_order",      2, { { P1, true }, { P2, true } },                        1, { P2 } },
    { "shift_queue",             3, { { P1, true }, { P2, false }, { P3, false } },        3, { P1, P2, P3 } },
    { "same_twice_queued",       2, { { P1, false }, { P1, false } },                      2, { P1, P1 } },
    { "same_twice_replace",      2, { { P1, true }, { P1, true } },                        1, { P1 } },
    { "replace_after_queue",     3, { { P1, false }, { P2, false }, { P3, true } },        1, { P3 } },
    { "standing_flag_move",      2, { { P1, false }, { P2, false } },                      2, { P1, P2 } },   // asked to stand; the move order type cannot, so it queues
    { "zero_twice_queued",       2, { { Z, false }, { Z, false } },                        1, { Z } },
    { "zero_then_replace",       2, { { P1, false }, { Z, true } },                        1, { Z } },
    { "zero_after_point_queued", 2, { { P1, false }, { Z, false } },                       1, { P1 } },
    { "point_after_zero_queued", 2, { { Z, false }, { P1, false } },                       2, { Z, P1 } },
    { "zero_after_two_points",   3, { { P1, false }, { P2, false }, { Z, false } },        2, { P1, P2 } },
};

void Apply(const Case& c, md::ai::OrderQueue& q) {
    for (int i = 0; i < c.n_ops; ++i) { const float p[3] = { c.ops[i].p.x, c.ops[i].p.y, c.ops[i].p.z }; q.Install(md::ai::kOrderMove, md::ai::Target{}, p, c.ops[i].replace); }
}

TEST(OrderQueue, QueuesAsTheOriginal) {
    for (const Case& c : kCases) {
        md::ai::OrderQueue q; Apply(c, q);
        ASSERT_EQ(q.Count(), c.n_want) << c.name;
        for (int i = 0; i < c.n_want; ++i) {
            EXPECT_EQ(q.At(i).type, md::ai::kOrderMove) << c.name;
            EXPECT_EQ(q.At(i).point[0], c.want[i].x) << c.name << " " << i;
            EXPECT_EQ(q.At(i).point[1], c.want[i].y) << c.name << " " << i;
            EXPECT_EQ(q.At(i).point[2], c.want[i].z) << c.name << " " << i;
        }
    }
}

TEST(OrderQueue, AnAddedOrderAsksForAPlanOnceAndADroppedOneDoesNot) {
    md::ai::OrderQueue q; const float z[3] = { 0.f, 0.f, 0.f }, p[3] = { 1.f, 2.f, 3.f };
    EXPECT_TRUE(q.Install(md::ai::kOrderMove, {}, p, false));
    EXPECT_TRUE(q.TakeReplan());
    EXPECT_FALSE(q.TakeReplan());
    EXPECT_FALSE(q.Install(md::ai::kOrderMove, {}, z, false));
    EXPECT_FALSE(q.TakeReplan());
}

TEST(OrderQueue, TheFixedArrayRefusesOverflow) {
    md::ai::OrderQueue q; const float p[3] = { 1.f, 2.f, 3.f };
    for (int i = 0; i < md::ai::OrderQueue::MAX; ++i) ASSERT_TRUE(q.Install(md::ai::kOrderMove, {}, p, false));
    EXPECT_FALSE(q.Install(md::ai::kOrderMove, {}, p, false));
    EXPECT_EQ(q.Count(), md::ai::OrderQueue::MAX);
}

}  // namespace
