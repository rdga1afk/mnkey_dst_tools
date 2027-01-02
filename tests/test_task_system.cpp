// AI slice 1, row A4: our task system against the original's, step by step (private planner_body.py; numbers only). Generated from the private vectors:
// after each step the current task «type@x;y;z#n» (n counts tasks started), the order queue length and what was asked of and told to the movement.
#include <cstdio>
#include <string>
#include <gtest/gtest.h>
#include "../game/src/ai/task_system.h"

namespace {

enum Do { ORDER, PLAN, TICK, RESET, UPDATED, MOVING, STATE };
struct Step { Do what; float point[3]; int arg; int key; const char* current; int orders; const char* calls; };
struct Case { const char* name; int n; Step steps[20]; };

const Case kCases[] = {
    { "first_order", 5, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { TICK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "" },
        { TICK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "" },
        { TICK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "" } } },
    { "new_order_running", 7, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { TICK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "" },
        { ORDER, {-40, 0, 7.5f}, 1, 0, "1d@100;5;200#1", 1, "" },
        { TICK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@-40;0;7.5#2", 1, "asked=0 prepare" },
        { TICK, {0, 0, 0}, 0, 0, "1d@-40;0;7.5#2", 1, "" } } },
    { "same_point_again", 6, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { TICK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "" },
        { ORDER, {100, 5, 200}, 1, 0, "1d@100;5;200#1", 1, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "" },
        { TICK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "" } } },
    { "shift_while_running", 6, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { TICK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "" },
        { ORDER, {-40, 0, 7.5f}, 0, 0, "1d@100;5;200#1", 2, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 2, "" },
        { TICK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 2, "" } } },
    { "new_order_moving", 5, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { MOVING, {0, 0, 0}, 1, 0, "1d@100;5;200#1", 1, "" },
        { ORDER, {-40, 0, 7.5f}, 1, 0, "1d@100;5;200#1", 1, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@-40;0;7.5#2", 1, "asked=1 stop prepare" } } },
    { "task_end", 5, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { TICK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "" },
        { RESET, {0, 0, 0}, 0, 0, "-", 0, "asked=0" },
        { TICK, {0, 0, 0}, 0, 0, "-", 0, "" } } },
    { "lost_while_running", 5, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { STATE, {0, 0, 0}, 0, 59, "1d@100;5;200#1", 1, "" },
        { TICK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "" },
        { TICK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "" } } },
    { "result_true_not_updated", 3, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { TICK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "" } } },
    { "arrived_by_tick", 5, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { UPDATED, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "" },
        { TICK, {0, 0, 0}, 0, 0, "-", 0, "asked=0" },
        { TICK, {0, 0, 0}, 0, 0, "-", 0, "" } } },
    { "not_arrived_tick", 4, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { UPDATED, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "" },
        { TICK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "" } } },
    { "shift_then_arrived", 6, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { ORDER, {-40, 0, 7.5f}, 0, 0, "1d@100;5;200#1", 2, "" },
        { UPDATED, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 2, "" },
        { TICK, {0, 0, 0}, 0, 0, "-", 1, "asked=0" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@-40;0;7.5#2", 1, "prepare" } } },
    { "six_plans_no_tick", 15, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { ORDER, {-40, 0, 7.5f}, 1, 0, "1d@100;5;200#1", 1, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@-40;0;7.5#2", 1, "asked=0 prepare" },
        { ORDER, {1, 2, 3}, 1, 0, "1d@-40;0;7.5#2", 1, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@1;2;3#3", 1, "asked=0 prepare" },
        { ORDER, {100, 5, 200}, 1, 0, "1d@1;2;3#3", 1, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@100;5;200#4", 1, "asked=0 prepare" },
        { ORDER, {-40, 0, 7.5f}, 1, 0, "1d@100;5;200#4", 1, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@-40;0;7.5#5", 1, "asked=0 prepare" },
        { ORDER, {1, 2, 3}, 1, 0, "1d@-40;0;7.5#5", 1, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@-40;0;7.5#5", 1, "" },
        { TICK, {0, 0, 0}, 0, 0, "1d@-40;0;7.5#5", 1, "" },
        { ORDER, {100, 5, 200}, 1, 0, "1d@-40;0;7.5#5", 1, "" },
        { PLAN, {0, 0, 0}, 0, 0, "1d@100;5;200#6", 1, "asked=0 prepare" } } },
};

struct World {
    int state[64]; bool moving = false; std::string calls;
    World() { for (int& s : state) s = -1; }
};
void Say(World& w, const char* what) { w.calls += (w.calls.empty() ? "" : " ") + std::string(what); }
bool Met(void* ctx, int key, int wanted) {   // a condition the case does not name is met; the standing character's answers are the base
    const World& w = *static_cast<World*>(ctx);
    if (key < 64 && w.state[key] >= 0) return w.state[key] == wanted;
    const int base[5][2] = { { 0x18, 0 }, { 0x53, 0 }, { 0x3c, 1 }, { 0x5a, 1 }, { 0x3b, 1 } };
    for (const auto& b : base) {
        if (b[0] == key) return b[1] == wanted;
    }
    return true;
}
float Ten(void*, int) { return 10.f; }
bool Moving(void* ctx) { World& w = *static_cast<World*>(ctx); Say(w, w.moving ? "asked=1" : "asked=0"); return w.moving; }
void Stop(void* ctx) { Say(*static_cast<World*>(ctx), "stop"); }
void Prepare(void* ctx) { Say(*static_cast<World*>(ctx), "prepare"); }

std::string Current(const md::ai::TaskSystem& t) {
    if (!t.HasTask()) return "-";
    char b[96];
    std::snprintf(b, sizeof b, "%x@%g;%g;%g#%d", t.Task().type, t.Task().point[0], t.Task().point[1], t.Task().point[2], t.TaskSerial());
    return b;
}

struct Replay {
    md::ai::Planner planner;
    md::ai::TaskSystem tasks;
    World world;
    md::ai::PlanWorld pw; md::ai::Mover mover;
    Replay(const Case& c) {
        pw.ctx = &world; pw.met = Met; pw.score = Ten;
        mover.ctx = &world; mover.stopped = Moving; mover.stop = Stop; mover.prepare = Prepare;
        if (std::string(c.name) == "not_arrived_tick") world.state[1] = 0;   // the case starts with «not at the location»
    }
    void Do_(const Step& s) {
        world.calls.clear();
        switch (s.what) {
            case ORDER: tasks.orders.Install(md::ai::kOrderMove, {}, s.point, s.arg != 0); break;
            case PLAN: tasks.Plan(planner, pw, mover); break;
            case TICK: tasks.Tick(pw, mover); break;
            case RESET: tasks.End(pw, mover); break;
            case UPDATED: tasks.Updated(); break;
            case MOVING: world.moving = s.arg != 0; break;
            case STATE: world.state[s.key] = s.arg; break;
        }
    }
};

TEST(TaskSystem, StepsAsTheOriginal) {
    for (const Case& c : kCases) {
        static Replay* run = nullptr;
        delete run; run = new Replay(c);
        for (int i = 0; i < c.n; ++i) {
            run->Do_(c.steps[i]);
            EXPECT_EQ(Current(run->tasks), c.steps[i].current) << c.name << " step " << i;
            EXPECT_EQ(run->tasks.orders.Count(), c.steps[i].orders) << c.name << " step " << i;
            EXPECT_EQ(run->world.calls, c.steps[i].calls) << c.name << " step " << i;
            EXPECT_EQ(run->tasks.Planned(), 0) << c.name << " step " << i;
        }
    }
}

TEST(TaskSystem, ATaskWhoseConditionsFailAtItsTurnIsNotStarted) {
    const Case c{ "x", 0, {} };
    Replay run(c);
    const float p[3] = { 1.f, 2.f, 3.f };
    run.tasks.orders.Install(md::ai::kOrderMove, {}, p, true);
    run.tasks.Plan(run.planner, run.pw, run.mover);
    ASSERT_TRUE(run.tasks.HasTask());
    run.tasks.Updated();
    run.world.state[1] = 1;
    run.tasks.Tick(run.pw, run.mover);
    EXPECT_FALSE(run.tasks.HasTask());
    EXPECT_TRUE(run.tasks.WantsPlan());
}

}  // namespace
