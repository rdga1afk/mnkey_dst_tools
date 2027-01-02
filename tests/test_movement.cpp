// AI slice 1, row A5: our movement against the original's functions (private planner_move.py; numbers only). Generated from the private vectors.
#include <string>
#include <gtest/gtest.h>
#include "../game/src/ai/movement.h"
#include "../game/src/ai/task_system.h"

namespace {

struct Fields { bool path; int busy; int state; bool pending; int tries; int mode; };
struct State { Fields f; bool moving; bool arrived; bool stopped; };
struct Dest { const char* name; float target[3]; bool has_previous; float previous[3]; Fields f; bool same_region; bool handed; float requested[3]; float destination[3]; bool pending; int tries; const char* calls; };

const State kStates[] = {
    { { false, 0, 0, false, 0, 0 }, false, false, true },
    { { true, 0, 0, false, 0, 0 }, false, false, false },
    { { true, 0, 3, false, 0, 0 }, false, true, false },
    { { true, 0, 3, false, 0, 2 }, false, false, false },
    { { true, 0, 3, true, 0, 0 }, false, false, false },
    { { true, 0, 3, true, 15, 0 }, false, false, false },
    { { true, 0, 3, true, 16, 0 }, false, true, false },
    { { true, 1, 0, false, 0, 0 }, false, false, true },
    { { true, 1, 0, false, 0, 0 }, true, false, false },
    { { true, 1, 0, true, 0, 0 }, false, false, false },
    { { true, 0, 1, false, 0, 0 }, false, false, false },
};

const Dest kDests[] = {
    { "first_far", {200, 0, 0}, false, {0, 0, 0}, { true, 0, 0, false, 0, 0 }, true, true, {200, 0, 0}, {200, 0, 0}, false, 0, "path" },
    { "own_place_0.999", {0.999f, 0, 0}, false, {0, 0, 0}, { true, 0, 0, false, 0, 0 }, true, false, {0, 0, 0}, {0, 0, 0}, false, 0, "" },
    { "own_place_1.0", {1, 0, 0}, false, {0, 0, 0}, { true, 0, 0, false, 0, 0 }, true, true, {1, 0, 0}, {1, 0, 0}, false, 0, "path" },
    { "again_moved_1.999_state3", {201.999f, 0, 0}, true, {200, 0, 0}, { true, 0, 3, false, 0, 0 }, true, false, {200, 0, 0}, {0, 0, 0}, false, 0, "" },
    { "again_moved_2.0_state3", {202, 0, 0}, true, {200, 0, 0}, { true, 0, 3, false, 0, 0 }, true, true, {202, 0, 0}, {202, 0, 0}, false, 0, "path" },
    { "again_moved_1.999_busy88", {201.999f, 0, 0}, true, {200, 0, 0}, { true, 1, 0, false, 0, 0 }, true, false, {200, 0, 0}, {0, 0, 0}, false, 0, "" },
    { "again_same_walking", {200, 0, 0}, true, {200, 0, 0}, { true, 0, 1, false, 0, 0 }, true, true, {200, 0, 0}, {200, 0, 0}, false, 0, "path" },
    { "pending_moved_2.0", {202, 0, 0}, true, {200, 0, 0}, { true, 0, 0, true, 5, 0 }, true, false, {200, 0, 0}, {0, 0, 0}, true, 5, "" },
    { "pending_moved_2.001", {202.001f, 0, 0}, true, {200, 0, 0}, { true, 0, 0, true, 5, 0 }, true, true, {202.001007f, 0, 0}, {202.001007f, 0, 0}, false, 0, "path" },
    { "other_region_first", {200, 0, 0}, false, {0, 0, 0}, { true, 0, 0, false, 0, 0 }, false, true, {200, 0, 0}, {200, 0, 0}, true, 0, "slide path" },
};

void Set(md::ai::Movement& m, const Fields& f) { m.has_path = f.path; m.path_busy = f.busy; m.path_state = f.state; m.pending = f.pending; m.tries = f.tries; m.mode = f.mode; }

TEST(Movement, ArrivedAndStoppedAsTheOriginal) {
    int k = 0;
    for (const State& s : kStates) {
        md::ai::Movement m; Set(m, s.f); m.moving = s.moving;
        EXPECT_EQ(m.Arrived(), s.arrived) << k;
        EXPECT_EQ(m.Stopped(), s.stopped) << k;
        ++k;
    }
}

struct Seen { std::string calls; bool same; };
void Say(void* c, const char* s) { std::string& out = static_cast<Seen*>(c)->calls; out += (out.empty() ? "" : " ") + std::string(s); }

TEST(Movement, ANewDestinationAsTheOriginal) {
    for (const Dest& c : kDests) {
        md::ai::Movement m; Set(m, c.f);
        if (c.has_previous) { for (int i = 0; i < 3; ++i) m.requested[i] = c.previous[i]; }
        Seen seen{ {}, c.same_region };
        md::ai::MoveWorld w;
        w.ctx = &seen;
        w.same_region = [](void* x, const float*) { return static_cast<Seen*>(x)->same; };
        w.slide = [](void* x, const float*, const float* t, float, float* out) { Say(x, "slide"); out[0] = t[0]; out[1] = t[1]; out[2] = t[2]; };
        w.takes_roads = [](void*) { return true; };
        w.road_route = [](void* x, const float*) { Say(x, "road"); return false; };
        w.request_path = [](void* x, const float*, int) { Say(x, "path"); };
        m.SetDestination(w, c.target, 1);
        EXPECT_EQ(seen.calls, c.calls) << c.name;
        EXPECT_EQ(m.pending, c.pending) << c.name;
        EXPECT_EQ(m.tries, c.tries) << c.name;
        for (int i = 0; i < 3; ++i) {
            EXPECT_EQ(m.requested[i], c.requested[i]) << c.name;
            EXPECT_EQ(m.destination[i], c.destination[i]) << c.name;
        }
    }
}

// The move task's own step and the movement's next turn, for a character with one move order («walking», «arrived», «stopped», «not settled», «at the location»).
struct Step { const char* name; Fields f; bool at_location; int orders_after_sync; bool task_after_ticks; };
const Step kSteps[] = {
    { "walking", { true, 0, 0, false, 0, 0 }, false, 1, true },
    { "arrived", { true, 0, 3, false, 0, 0 }, false, 0, true },
    { "stopped", { true, 1, 0, false, 0, 0 }, false, 0, false },
    { "arrived_not_settled", { true, 0, 3, true, 0, 0 }, false, 1, true },
    { "condition_at_location", { true, 0, 0, false, 0, 0 }, true, 1, false },
};

struct Walk { md::ai::Movement move; bool at_location; };

TEST(Movement, TheMoveTaskEndsAsTheOriginal) {
    for (const Step& s : kSteps) {
        static md::ai::Planner planner;
        md::ai::TaskSystem tasks;
        Walk walk; Set(walk.move, s.f); walk.at_location = s.at_location;
        md::ai::PlanWorld pw;
        pw.ctx = &walk;
        pw.met = [](void* x, int key, int wanted) {
            if (key == 1) return static_cast<Walk*>(x)->at_location == (wanted != 0);
            return wanted == (key == 0x3c || key == 0x5a || key == 0x3b ? 1 : 0);
        };
        pw.score = [](void*, int) { return 10.f; };
        md::ai::Mover mv;
        mv.ctx = &walk;
        mv.stopped = [](void* x) { return static_cast<Walk*>(x)->move.Stopped(); };
        mv.arrived = [](void* x) { return static_cast<Walk*>(x)->move.Arrived(); };
        mv.stop = [](void*) {};
        mv.prepare = [](void*) {};
        mv.go = [](void*, const float*) {};
        const float p[3] = { 100.f, 5.f, 200.f };
        tasks.orders.Install(md::ai::kOrderMove, {}, p, true);
        tasks.Plan(planner, pw, mv);
        tasks.Update(mv);
        tasks.Sync(pw, mv);
        EXPECT_EQ(tasks.orders.Count(), s.orders_after_sync) << s.name;
        tasks.Tick(pw, mv);
        tasks.Tick(pw, mv);
        EXPECT_EQ(tasks.HasTask(), s.task_after_ticks) << s.name;
    }
}

}  // namespace
