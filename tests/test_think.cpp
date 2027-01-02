// AI slice 1: the per-frame think against the original's, step by step (private planner_think.py; numbers only). Generated from the private vectors:
// after each step the current task «type@x;y;z#n», the order queue length and what was asked of and told to the movement.
#include <cstdio>
#include <string>
#include <gtest/gtest.h>
#include "../game/src/ai/movement.h"
#include "../game/src/ai/task_system.h"

namespace {

enum Do { ORDER, THINK, TICK, UPDATE, SYNC, STATE, MOVE };
struct Step { Do what; float point[3]; int arg; int key; const char* current; int orders; const char* calls; };
struct Case { const char* name; int n; Step steps[12]; };

const Case kCases[] = {
    { "first_order", 4, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { THINK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { THINK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "" },
        { THINK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "" } } },
    { "same_point_again", 5, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { THINK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { ORDER, {100, 5, 200}, 1, 0, "1d@100;5;200#1", 1, "" },
        { THINK, {0, 0, 0}, 0, 0, "1d@100;5;200#2", 1, "prepare" },
        { THINK, {0, 0, 0}, 0, 0, "1d@100;5;200#2", 1, "" } } },
    { "new_point", 4, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { THINK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { ORDER, {-40, 0, 7.5f}, 1, 0, "1d@100;5;200#1", 1, "" },
        { THINK, {0, 0, 0}, 0, 0, "1d@-40;0;7.5#2", 1, "prepare" } } },
    { "shift_restarts_front", 5, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { THINK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { ORDER, {-40, 0, 7.5f}, 0, 0, "1d@100;5;200#1", 2, "" },
        { THINK, {0, 0, 0}, 0, 0, "1d@100;5;200#2", 2, "prepare" },
        { THINK, {0, 0, 0}, 0, 0, "1d@100;5;200#2", 2, "" } } },
    { "arrived_by_update", 7, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { THINK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { MOVE, {0, 0, 0}, 3, 0, "1d@100;5;200#1", 1, "" },
        { UPDATE, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "go(100;5;200) report" },
        { SYNC, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 0, "" },
        { THINK, {0, 0, 0}, 0, 0, "-", 0, "stop" },
        { THINK, {0, 0, 0}, 0, 0, "-", 0, "stop" } } },
    { "arrived_seen_by_think", 6, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { THINK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { MOVE, {0, 0, 0}, 3, 0, "1d@100;5;200#1", 1, "" },
        { THINK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "report" },
        { SYNC, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 0, "" },
        { THINK, {0, 0, 0}, 0, 0, "-", 0, "stop" } } },
    { "result_true_not_updated", 5, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { THINK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { STATE, {0, 0, 0}, 1, 1, "1d@100;5;200#1", 1, "" },
        { THINK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "" },
        { THINK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "" } } },
    { "result_true_updated", 6, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { THINK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { UPDATE, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "go(100;5;200)" },
        { STATE, {0, 0, 0}, 1, 1, "1d@100;5;200#1", 1, "" },
        { THINK, {0, 0, 0}, 0, 0, "-", 0, "stop" },
        { THINK, {0, 0, 0}, 0, 0, "-", 0, "stop" } } },
    { "conditions_lost", 5, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { THINK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { STATE, {0, 0, 0}, 0, 59, "1d@100;5;200#1", 1, "" },
        { THINK, {0, 0, 0}, 0, 0, "-", 0, "stop" },
        { THINK, {0, 0, 0}, 0, 0, "-", 0, "stop" } } },
    { "queue_then_arrive", 10, {
        { ORDER, {100, 5, 200}, 1, 0, "-", 1, "" },
        { THINK, {0, 0, 0}, 0, 0, "1d@100;5;200#1", 1, "prepare" },
        { ORDER, {-40, 0, 7.5f}, 0, 0, "1d@100;5;200#1", 2, "" },
        { THINK, {0, 0, 0}, 0, 0, "1d@100;5;200#2", 2, "prepare" },
        { MOVE, {0, 0, 0}, 3, 0, "1d@100;5;200#2", 2, "" },
        { UPDATE, {0, 0, 0}, 0, 0, "1d@100;5;200#2", 2, "go(100;5;200) report" },
        { SYNC, {0, 0, 0}, 0, 0, "1d@100;5;200#2", 1, "" },
        { MOVE, {0, 0, 0}, 0, 0, "1d@100;5;200#2", 1, "" },
        { THINK, {0, 0, 0}, 0, 0, "1d@-40;0;7.5#3", 1, "prepare" },
        { THINK, {0, 0, 0}, 0, 0, "1d@-40;0;7.5#3", 1, "" } } },
    { "no_orders", 2, {
        { THINK, {0, 0, 0}, 0, 0, "-", 0, "stop" },
        { THINK, {0, 0, 0}, 0, 0, "-", 0, "stop" } } },
};

struct World { int result = 0; int reachable = 1; md::ai::Movement move; std::string calls; };
World& W(void* c) { return *static_cast<World*>(c); }
void Say(void* c, const std::string& s) { W(c).calls += (W(c).calls.empty() ? "" : " ") + s; }
bool Met(void* c, int key, int wanted) {
    const int state[6][2] = { { 0x18, 0 }, { 0x53, 0 }, { 0x3c, 1 }, { 0x5a, 1 }, { 0x3b, W(c).reachable }, { 0x1, W(c).result } };
    for (const auto& s : state) {
        if (s[0] == key) return s[1] == wanted;
    }
    return true;
}
md::ai::Mover MoverOf(World& w) {
    md::ai::Mover m;
    m.ctx = &w;
    m.stopped = [](void* c) { return W(c).move.Stopped(); };
    m.arrived = [](void* c) { return W(c).move.Arrived(); };
    m.walking = [](void* c) { return W(c).move.moving; };
    m.at_point = [](void* c, const float* p) { return W(c).move.AtPoint(p); };
    m.stop = [](void* c) { Say(c, "stop"); };
    m.prepare = [](void* c) { Say(c, "prepare"); };
    m.report_arrival = [](void* c, const md::ai::Target&) { Say(c, "report"); };
    m.go = [](void* c, const float* p) { char b[96]; std::snprintf(b, sizeof b, "go(%g;%g;%g)", p[0], p[1], p[2]); Say(c, b); };
    return m;
}

TEST(Think, StepsAsTheOriginal) {
    static md::ai::Planner planner;
    for (const Case& c : kCases) {
        md::ai::TaskSystem tasks;
        World world;
        md::ai::PlanWorld pw;
        pw.ctx = &world; pw.met = Met; pw.score = [](void*, int) { return 10.f; };
        const md::ai::Mover mover = MoverOf(world);
        for (int i = 0; i < c.n; ++i) {
            const Step& s = c.steps[i];
            world.calls.clear();
            switch (s.what) {
                case ORDER: tasks.orders.Install(md::ai::kOrderMove, {}, s.point, s.arg != 0); break;
                case THINK: tasks.Think(planner, pw, mover); break;
                case TICK: tasks.Tick(pw, mover); break;
                case UPDATE: tasks.Update(mover); break;
                case SYNC: tasks.Sync(pw, mover); break;
                case STATE: (s.key == 0x3b ? world.reachable : world.result) = s.arg; break;
                case MOVE: world.move.path_state = s.arg; break;
            }
            char cur[96] = "-";
            if (tasks.HasTask()) std::snprintf(cur, sizeof cur, "%x@%g;%g;%g#%d", tasks.Task().type, tasks.Task().point[0], tasks.Task().point[1], tasks.Task().point[2], tasks.TaskSerial());
            EXPECT_STREQ(cur, s.current) << c.name << " step " << i;
            EXPECT_EQ(tasks.orders.Count(), s.orders) << c.name << " step " << i;
            EXPECT_EQ(world.calls, s.calls) << c.name << " step " << i;
        }
    }
}

}  // namespace
