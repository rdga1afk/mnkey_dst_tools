// AI slice 1, row A3: our planner against what the original's planner did with the same queued order and the same world answers (private planner_plan.py; numbers only).
// Generated from the private vectors: plan = the tasks queued, in order; built = every search node, in the order it was built. Text form «type@x;y;z», hex types.
#include <cstdio>
#include <string>
#include <gtest/gtest.h>
#include "../game/src/ai/planner.h"

namespace {

struct Scored { int type; float value; };
struct Case { const char* name; int n_ops; float op[2][3]; bool replace[2]; int n_state; int state[16][2]; bool finds_nothing; float score; const char* plan; const char* built; int n_scores; Scored scores[12]; };

const Case kCases[] = {
    { "stand_single", 1, { {100,5,200} }, { true }, 0, {  }, false, 10.0f,
      "1d@100;5;200",
      "1d@100;5;200", 0, {  } },
    { "stand_order_during", 2, { {100,5,200}, {-40,0,7.5f} }, { true, true }, 0, {  }, false, 10.0f,
      "1d@-40;0;7.5",
      "1d@-40;0;7.5", 0, {  } },
    { "stand_shift_queue", 2, { {100,5,200}, {-40,0,7.5f} }, { true, false }, 0, {  }, false, 10.0f,
      "1d@100;5;200",
      "1d@100;5;200", 0, {  } },
    { "stand_same_twice", 2, { {100,5,200}, {100,5,200} }, { false, false }, 0, {  }, false, 10.0f,
      "1d@100;5;200",
      "1d@100;5;200", 0, {  } },
    { "stand_zero_point", 1, { {0,0,0} }, { true }, 0, {  }, false, 10.0f,
      "1d@0;0;0",
      "1d@0;0;0", 0, {  } },
    { "in_bed", 1, { {100,5,200} }, { true }, 1, { {83,1} }, false, 10.0f,
      "74@100;5;200 1d@100;5;200",
      "1d@100;5;200 74@100;5;200 d0@100;5;200 101@100;5;200", 0, {  } },
    { "crouching", 1, { {100,5,200} }, { true }, 1, { {24,1} }, false, 10.0f,
      "1c@100;5;200 1d@100;5;200",
      "1d@100;5;200 1c@100;5;200", 0, {  } },
    { "in_bed_and_crouching", 1, { {100,5,200} }, { true }, 2, { {83,1}, {24,1} }, false, 10.0f,
      "74@100;5;200 1c@100;5;200 1d@100;5;200",
      "1d@100;5;200 74@100;5;200 d0@100;5;200 101@100;5;200 1c@100;5;200 74@100;5;200 d0@100;5;200 101@100;5;200", 0, {  } },
    { "destination_unreachable", 1, { {100,5,200} }, { true }, 1, { {59,0} }, false, 10.0f,
      "48@100;5;200 55@100;5;200 1d@100;5;200",
      "1d@100;5;200 55@100;5;200 48@100;5;200 51@100;5;200 11f@100;5;200", 0, {  } },
    { "place_closed", 1, { {100,5,200} }, { true }, 1, { {90,0} }, true, 0.0f,
      "",
      "1d@100;5;200 7a@100;5;200 68@0;0;0 10e@100;5;200 68@0;0;0", 0, {  } },
    { "place_not_entered", 1, { {100,5,200} }, { true }, 1, { {60,0} }, true, 10.0f,
      "4a@100;5;200 54@100;5;200 1d@100;5;200",
      "1d@100;5;200 54@100;5;200 4a@100;5;200", 0, {  } },
    { "unreachable_nothing_found", 1, { {100,5,200} }, { true }, 1, { {59,0} }, true, 0.0f,
      "",
      "1d@100;5;200 55@100;5;200 68@0;0;0", 0, {  } },
    { "crouching_unreachable", 1, { {100,5,200} }, { true }, 2, { {24,1}, {59,0} }, false, 10.0f,
      "1c@100;5;200 1d@100;5;200 48@100;5;200 55@100;5;200",
      "1d@100;5;200 55@100;5;200 48@100;5;200 51@100;5;200 11f@100;5;200 1c@100;5;200", 0, {  } },
    { "in_bed_no_way_out", 1, { {100,5,200} }, { true }, 2, { {83,1}, {45,0} }, false, 0.0f,
      "",
      "1d@100;5;200 74@100;5;200 68@0;0;0 d0@100;5;200 68@0;0;0 101@100;5;200 68@0;0;0", 0, {  } },
    { "locked_in", 1, { {100,5,200} }, { true }, 3, { {59,0}, {54,1}, {57,0} }, false, 10.0f,
      "4c@100;5;200 48@100;5;200 55@100;5;200 1d@100;5;200 7b@100;5;200 11d@100;5;200 122@100;5;200 52@100;5;200 51@100;5;200",
      "1d@100;5;200 55@100;5;200 48@100;5;200 52@100;5;200 4c@100;5;200 4e@100;5;200 52@100;5;200 51@100;5;200 52@100;5;200 7b@100;5;200 8c@100;5;200 52@100;5;200 11d@100;5;200 122@100;5;200 51@100;5;200 52@100;5;200 11f@100;5;200", 0, {  } },
    { "all_against", 1, { {100,5,200} }, { true }, 13, { {24,1}, {83,1}, {60,0}, {90,0}, {59,0}, {54,1}, {57,0}, {55,1}, {58,0}, {27,0}, {70,1}, {128,1}, {5,0} }, true, 0.0f,
      "",
      "1d@100;5;200 55@100;5;200 68@0;0;0 7a@100;5;200 68@0;0;0 68@0;0;0 10e@100;5;200 68@0;0;0 54@100;5;200 4a@100;5;200 53@100;5;200 74@100;5;200 d0@100;5;200 101@100;5;200 1c@100;5;200 74@100;5;200 d0@100;5;200 101@100;5;200 68@0;0;0 68@0;0;0 74@100;5;200 d0@100;5;200 101@100;5;200 1c@100;5;200 74@100;5;200 d0@100;5;200 101@100;5;200", 0, {  } },
    { "scores_rising", 1, { {100,5,200} }, { true }, 3, { {59,0}, {54,1}, {57,0} }, false, 10.0f,
      "7b@100;5;200 48@100;5;200 55@100;5;200 1d@100;5;200 122@100;5;200 11d@100;5;200 4c@100;5;200 52@100;5;200 51@100;5;200",
      "1d@100;5;200 55@100;5;200 48@100;5;200 52@100;5;200 4c@100;5;200 4e@100;5;200 52@100;5;200 51@100;5;200 52@100;5;200 7b@100;5;200 8c@100;5;200 52@100;5;200 11d@100;5;200 122@100;5;200 51@100;5;200 52@100;5;200 11f@100;5;200", 9, { {0x4c,11.0f}, {0x4e,12.0f}, {0x7b,30.0f}, {0x8c,14.0f}, {0x11d,15.0f}, {0x122,16.0f}, {0x52,3.0f}, {0x51,40.0f}, {0x11f,20.0f} } },
    { "scores_falling", 1, { {100,5,200} }, { true }, 3, { {59,0}, {54,1}, {57,0} }, false, 10.0f,
      "52@100;5;200 51@100;5;200 55@100;5;200 1d@100;5;200",
      "1d@100;5;200 55@100;5;200 48@100;5;200 52@100;5;200 4c@100;5;200 4e@100;5;200 52@100;5;200 51@100;5;200 52@100;5;200 7b@100;5;200 8c@100;5;200 52@100;5;200 11d@100;5;200 122@100;5;200 51@100;5;200 52@100;5;200 11f@100;5;200", 9, { {0x4c,60.0f}, {0x4e,50.0f}, {0x7b,2.0f}, {0x8c,40.0f}, {0x11d,1.5f}, {0x122,25.0f}, {0x52,90.0f}, {0x48,1.0f}, {0x55,70.0f} } },
    { "scores_some_zero", 1, { {100,5,200} }, { true }, 3, { {59,0}, {54,1}, {57,0} }, false, 10.0f,
      "11d@100;5;200 48@100;5;200 55@100;5;200 1d@100;5;200 122@100;5;200 52@100;5;200 11f@100;5;200",
      "1d@100;5;200 55@100;5;200 48@100;5;200 52@100;5;200 4c@100;5;200 4e@100;5;200 52@100;5;200 51@100;5;200 52@100;5;200 7b@100;5;200 8c@100;5;200 52@100;5;200 11d@100;5;200 122@100;5;200 51@100;5;200 52@100;5;200 11f@100;5;200", 5, { {0x4c,0.0f}, {0x52,4.0f}, {0x7b,0.0f}, {0x48,50.0f}, {0x51,2.0f} } },
    { "scores_crouching", 1, { {100,5,200} }, { true }, 2, { {24,1}, {59,0} }, false, 1.0f,
      "1c@100;5;200 1d@100;5;200 11f@100;5;200 55@100;5;200",
      "1d@100;5;200 55@100;5;200 48@100;5;200 51@100;5;200 11f@100;5;200 1c@100;5;200", 5, { {0x1c,1.0f}, {0x55,80.0f}, {0x48,3.0f}, {0x51,70.0f}, {0x11f,90.0f} } },
    { "scores_closed", 1, { {100,5,200} }, { true }, 13, { {24,1}, {83,1}, {60,0}, {90,0}, {59,0}, {54,1}, {57,0}, {55,1}, {58,0}, {27,0}, {70,1}, {128,1}, {5,0} }, true, 1.0f,
      "d0@100;5;200 1c@100;5;200 1d@100;5;200 101@100;5;200 74@100;5;200",
      "1d@100;5;200 55@100;5;200 68@0;0;0 7a@100;5;200 68@0;0;0 68@0;0;0 10e@100;5;200 68@0;0;0 54@100;5;200 4a@100;5;200 53@100;5;200 74@100;5;200 d0@100;5;200 101@100;5;200 1c@100;5;200 74@100;5;200 d0@100;5;200 101@100;5;200 68@0;0;0 68@0;0;0 74@100;5;200 d0@100;5;200 101@100;5;200 1c@100;5;200 74@100;5;200 d0@100;5;200 101@100;5;200", 10, { {0x55,2.0f}, {0x7a,40.0f}, {0x10e,5.0f}, {0x54,60.0f}, {0x4a,3.0f}, {0x53,7.0f}, {0x74,1.0f}, {0xd0,20.0f}, {0x101,4.0f}, {0x1c,50.0f} } },
    { "score_under_ten", 1, { {100,5,200} }, { true }, 0, {  }, false, 2.5f,
      "1d@100;5;200",
      "1d@100;5;200", 1, { {0x1d,2.5f} } },
};

std::string Entry(int type, const float* p) {
    char b[96];
    std::snprintf(b, sizeof b, "%x@%g;%g;%g", type, p[0], p[1], p[2]);
    return b;
}

bool MetIn(void* ctx, int key, int wanted) {   // a condition the case does not name is met; the standing character's answers are the base
    const Case& c = *static_cast<const Case*>(ctx);
    for (int i = 0; i < c.n_state; ++i) {
        if (c.state[i][0] == key) return c.state[i][1] == wanted;
    }
    const int base[5][2] = { { 0x18, 0 }, { 0x53, 0 }, { 0x3c, 1 }, { 0x5a, 1 }, { 0x3b, 1 } };
    for (const auto& b : base) {
        if (b[0] == key) return b[1] == wanted;
    }
    return true;
}
float ScoreIn(void* ctx, int type) {   // 10 unless the case gives the type its own score
    const Case& c = *static_cast<const Case*>(ctx);
    for (int i = 0; i < c.n_scores; ++i) {
        if (c.scores[i].type == type) return c.scores[i].value;
    }
    return 10.f;
}
md::ai::Target FindIn(void* ctx, int, const md::ai::Target&) {
    md::ai::Target t;
    if (!static_cast<const Case*>(ctx)->finds_nothing) t.kind = 0;   // the vectors' finder answers with an empty object of kind 0
    return t;
}

float PlanFront(const Case& c, md::ai::Planner& planner, md::ai::PlanWorld world) {
    md::ai::OrderQueue q;
    for (int i = 0; i < c.n_ops; ++i) q.Install(md::ai::kOrderMove, {}, c.op[i], c.replace[i]);
    world.ctx = const_cast<Case*>(&c);
    return planner.Plan(world, q.At(0));
}

md::ai::PlanWorld World() {
    md::ai::PlanWorld w;
    w.met = MetIn; w.score = ScoreIn; w.find = FindIn;
    return w;
}

TEST(Planner, PlansAsTheOriginal) {
    static md::ai::Planner planner;
    for (const Case& c : kCases) {
        const float score = PlanFront(c, planner, World());
        std::string plan, built;
        for (int i = 0; i < planner.Steps(); ++i) plan += (i ? " " : "") + Entry(planner.Step(i).type, planner.Step(i).point);
        for (int i = 0; i < planner.Nodes(); ++i) built += (i ? " " : "") + Entry(planner.NodeType(i), planner.NodePoint(i));
        EXPECT_EQ(score, c.score) << c.name;
        EXPECT_EQ(plan, c.plan) << c.name;
        EXPECT_EQ(built, c.built) << c.name;
    }
}

TEST(Planner, AScoreOfNothingGivesNoPlan) {
    static md::ai::Planner planner;
    md::ai::PlanWorld w = World();
    w.score = [](void*, int) { return 0.f; };
    EXPECT_EQ(PlanFront(kCases[0], planner, w), 0.f);
    EXPECT_EQ(planner.Steps(), 0);
}

}  // namespace
