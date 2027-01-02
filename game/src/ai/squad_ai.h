#pragma once
// The AI chain (order queue, planner, task system, movement) on the characters of the slice squad (AI slice 1, rows A4-A5 in the game and T3). Behind MD_AI=1 with MD_SLICE=1.
// The walk is the ported per-frame one (walk.h) around a body of ours: the squad's own step (slice_squad.h) stands for the original's physics proxy.
// DEVIATION: the body is not Havok; it is drawn where it is (the original draws it a little ahead, which is not used here).
// Declared for slice 1 (a standing, healthy character): the five conditions of the move order are true and the order's score is 10; the original computes both.
// DEVIATION: the path comes from our navigation; what its answer means for the movement's state is ours too: a path = moving, its end = «at the end of the path»,
// no path = stopped, a tile not ready = asked again next frame.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <monkey_dust/world/slice_squad.h>
#include "movement.h"
#include "task_system.h"
#include "walk.h"

// No fused multiply-add here: the original rounds after each operation, and a «a*b - c» fused by our compiler turns two equal readings into a small speed.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC push_options
#pragma GCC optimize("fp-contract=off")
#endif

namespace md::ai {

inline constexpr float kUnitsPerMetre = 10.f;   // the chain works in the original's units, on absolute positions
inline constexpr int kKeyAtLocation = 0x1;

// A path in the squad's own metres. Returns the number of points; 0 with busy = ask again later, 0 without = there is no way.
enum class PathEnd {
    kGoal,    // the last point is the goal
    kCut,     // the way goes on past the last point (no more room for points): ask again there
    kShort,   // the goal was not reached (it lies outside the loaded ground, or no way leads to it): ask again there while that brings the character closer
};
struct PathFn {
    void* ctx = nullptr;
    int (*find)(void* ctx, const float* from, const float* to, float (*out)[3], int max, bool& busy, PathEnd& end) = nullptr;
};

class SquadAi {
public:
    float origin_x = 0.f, origin_z = 0.f;   // absolute metres = squad metres + origin

    // A move order for character i; point in absolute metres. queue = after the orders already there.
    bool OrderMove(int i, const float point_m[3], bool walk, bool queue) {
        if (i < 0 || i >= md::world::kSliceMaxChars) return false;
        Agent& a = agent_[i];
        a.used = true; a.slow = walk;
        const float p[3] = { point_m[0] * kUnitsPerMetre, point_m[1] * kUnitsPerMetre, point_m[2] * kUnitsPerMetre };
        return a.ts.orders.Install(kOrderMove, Target{}, p, !queue);
    }

    // One frame of the chain, before the squad's own step: movement and body, then the task tick, then the think.
    void Tick(md::world::SliceSquad& squad, const PathFn& path) {
        for (int i = 0; i < squad.n; ++i) {
            Agent& a = agent_[i];
            if (!a.used) continue;
            a.self = this; a.ch = &squad.c[i]; a.path = path;
            Sense(a);
            const Mover mover = MakeMover(a);
            const PlanWorld world = MakeWorld(a);
            a.ts.Update(mover);
            a.ts.Sync(world, mover);
            a.ts.Tick(world, mover);
            a.ts.Think(planner_, world, mover);
        }
    }

    bool Used(int i) const { return i >= 0 && i < md::world::kSliceMaxChars && agent_[i].used; }
    const TaskSystem& Tasks(int i) const { return agent_[i].ts; }
    const Movement& Move(int i) const { return agent_[i].mv; }
    const Walk& Walking(int i) const { return agent_[i].walk; }
    void Reset() { for (Agent& a : agent_) a = Agent{}; }

    // After the squad's own step of the same frame: the walk reads where the body was and where it is now.
    void AfterStep(md::world::SliceSquad& squad, float dt) {
        for (int i = 0; i < squad.n; ++i) {
            Agent& a = agent_[i];
            if (!a.used) continue;
            Body b;
            b.self = this; b.ch = &squad.c[i];
            b.at = { a.mv.position[0], a.mv.position[1], a.mv.position[2] };
            a.walk.position = b.at;
            a.walk.max_speed = a.walk.terrain_speed = squad.c[i].cap;
            if (dt > 0.f) a.walk.Tick(b, dt, dt, 0.f);
        }
    }

    // The state of one character as text, read from the live objects. Points are in absolute metres. Returns the length (cut at size - 1).
    int Describe(const md::world::SliceSquad& squad, int i, char* out, int size) const {
        if (size <= 0) return 0;
        out[0] = 0;
        if (i < 0 || i >= squad.n) return 0;
        const Agent& a = agent_[i];
        const md::world::SliceChar& c = squad.c[i];
        int n = 0;
        auto add = [&](const char* fmt, auto... v) { if (n < size - 1) { const int w = snprintf(out + n, (size_t)(size - n), fmt, v...); n = w < size - n ? n + w : size - 1; } };
        auto point = [&](const float* p) { add("(%.2f %.2f %.2f)", p[0] / kUnitsPerMetre, p[1] / kUnitsPerMetre, p[2] / kUnitsPerMetre); };
        add("pos (%.2f %.2f %.2f)\norders %d:", c.pos[0] + origin_x, c.pos[1], c.pos[2] + origin_z, a.ts.orders.Count());
        for (int k = 0; k < a.ts.orders.Count() && k < 6; ++k) { add(" %d", a.ts.orders.At(k).type); point(a.ts.orders.At(k).point); }
        add("\nplan %d:", a.ts.Planned());
        for (int k = 0; k < a.ts.Planned() && k < 6; ++k) { add(" %d", a.ts.PlanAt(k).type); point(a.ts.PlanAt(k).point); }
        if (a.ts.HasTask()) { add("\ntask %d #%d ", a.ts.Task().type, a.ts.TaskSerial()); point(a.ts.Task().point); }
        else add("\ntask none #%d", a.ts.TaskSerial());
        add("\nmove mode %d, moving %d, path_state %d, path_busy %d\ndestination ", a.mv.mode, (int)a.mv.moving, a.mv.path_state, a.mv.path_busy);
        point(a.mv.destination);
        add("\nspeed %.2f m/s, walking %d\narrived %d stopped %d\n", a.walk.speed / kUnitsPerMetre, (int)a.walk.moving, (int)a.mv.Arrived(), (int)a.mv.Stopped());
        return n;
    }

    // FNV-1a over the chain's state of every character that has one; h unchanged when none has.
    uint64_t Hash(uint64_t h) const {
        auto mix = [&](uint64_t v) { for (int k = 0; k < 8; ++k) { h ^= (v >> (8 * k)) & 0xff; h *= 1099511628211ull; } };
        auto point = [&](const float* p) { for (int k = 0; k < 3; ++k) { uint32_t u; std::memcpy(&u, &p[k], 4); mix(u); } };
        for (int i = 0; i < md::world::kSliceMaxChars; ++i) {
            const Agent& a = agent_[i];
            if (!a.used) continue;
            mix((uint64_t)i); mix((uint64_t)a.ts.orders.Count());
            for (int k = 0; k < a.ts.orders.Count(); ++k) { mix((uint64_t)a.ts.orders.At(k).type); point(a.ts.orders.At(k).point); }
            mix((uint64_t)a.ts.Planned());
            for (int k = 0; k < a.ts.Planned(); ++k) { mix((uint64_t)a.ts.PlanAt(k).type); point(a.ts.PlanAt(k).point); }
            mix((uint64_t)a.ts.HasTask()); mix((uint64_t)a.ts.TaskSerial()); mix((uint64_t)a.ts.WantsPlan());
            if (a.ts.HasTask()) { mix((uint64_t)a.ts.Task().type); point(a.ts.Task().point); }
            point(a.mv.position); point(a.mv.requested); point(a.mv.destination);
            mix((uint64_t)a.mv.path_busy); mix((uint64_t)a.mv.path_state); mix((uint64_t)a.mv.moving);
            const float w[5] = { a.walk.speed, a.walk.facing.x, a.walk.facing.z, a.walk.velocity.x, a.walk.velocity.z };
            for (float f : w) { uint32_t u; std::memcpy(&u, &f, 4); mix(u); }
            mix((uint64_t)a.walk.moving);
        }
        return h;
    }
    bool Any() const { for (const Agent& a : agent_) if (a.used) return true; return false; }

private:
    struct Agent {
        bool used = false, slow = false, walking = false;   // slow: ordered at a walk; walking: the squad was given a path and has not reached its end
        PathEnd end = PathEnd::kGoal;   // how the path being walked ends
        float nearest = 0.f;            // of the points where a short path ended, the closest one to the goal (metres from it)
        TaskSystem ts;
        Movement mv;
        Walk walk;
        SquadAi* self = nullptr;
        md::world::SliceChar* ch = nullptr;
        PathFn path;
    };

    // The body of one character as the walk sees it. The squad's step has already moved it: «before» is the first reading, «after» everything past the path step.
    struct Body final : WalkBody {
        const SquadAi* self = nullptr;
        const md::world::SliceChar* ch = nullptr;
        WalkVec at;
        bool stepped = false;
        WalkVec Position() override {
            if (!stepped) return at;
            return { (ch->pos[0] + self->origin_x) * kUnitsPerMetre, ch->pos[1] * kUnitsPerMetre, (ch->pos[2] + self->origin_z) * kUnitsPerMetre };
        }
        WalkVec Velocity() override { return { ch->vel[0] * kUnitsPerMetre, ch->vel[1] * kUnitsPerMetre, ch->vel[2] * kUnitsPerMetre }; }
        WalkVec Direction() override { return Velocity(); }
        WalkVec Heading() override { return Velocity(); }
        void PathStep(float) override { stepped = true; }
        void Step(float) override { stepped = true; }
        // what an order's walk of a free character does not use, or our body does itself
        void SpeedLimit(float) override {}
        void Flag(bool) override {}
        void SetVelocity(const WalkVec&) override {}
        void Drive(const WalkVec&, float) override {}
        void Nudge() override {}
        void MoveTo(const WalkVec&, int) override {}
        bool Held() override { return false; }
        bool SteerByOwner() override { return false; }
        bool Fighting() override { return false; }
        float WantedSpeed() override { return 0.f; }
        WalkVec SteerPlain(float, const WalkVec&, const WalkVec&, bool, bool, float) override { return {}; }
        WalkVec SteerAround(float, const WalkVec&, const WalkVec&, bool, bool, float) override { return {}; }
        WalkVec SteerExtra(const WalkVec&, const WalkVec&) override { return {}; }
        void SteerDone(const WalkVec&, bool) override {}
        void AfterStep() override {}
        void Animate(float, bool) override {}
        void Face(const WalkVec&, const WalkVec&) override {}
        void Forward(const WalkVec&) override {}
        void Moved() override {}
        void Report(float) override {}
    };

    static Agent& A(void* ctx) { return *static_cast<Agent*>(ctx); }

    static void Halt(Agent& a) {
        a.ch->moving = false; a.walking = false;
        for (float& v : a.ch->vel) v = 0.f;
        a.mv.moving = false;
        a.mv.path_busy = 0; a.mv.path_state = 0;   // the path is dropped; only a failed request says «stopped»
    }

    // What the movement object knows at the start of the frame: where the character is and whether its path has ended.
    void Sense(Agent& a) {
        a.mv.position[0] = (a.ch->pos[0] + origin_x) * kUnitsPerMetre;
        a.mv.position[1] = a.ch->pos[1] * kUnitsPerMetre;
        a.mv.position[2] = (a.ch->pos[2] + origin_z) * kUnitsPerMetre;
        if (a.walking && !a.ch->moving && !GoOn(a)) { a.walking = false; a.mv.moving = false; a.mv.path_busy = 0; a.mv.path_state = 3; }
    }

    // The walk reached the end of a path that stops before the goal: ask for the next part. false = there is none, the walk is over.
    bool GoOn(Agent& a) {
        if (a.end == PathEnd::kGoal) return false;
        const float dx = (a.mv.destination[0] - a.mv.position[0]) / kUnitsPerMetre, dz = (a.mv.destination[2] - a.mv.position[2]) / kUnitsPerMetre;
        const float left = std::sqrt(dx * dx + dz * dz);
        if (a.end == PathEnd::kShort && !(left < a.nearest - 1.f)) return false;   // the last part did not bring it a metre closer
        const bool short_end = a.end == PathEnd::kShort;
        bool busy = false;
        if (!TakePath(a, a.mv.destination, busy)) return busy;   // busy: still walking, asked again next frame
        if (short_end) a.nearest = left;
        return true;
    }

    // Asks for a path to `destination` (chain units) and gives it to the squad character. false = none now.
    static bool TakePath(Agent& a, const float* destination, bool& busy) {
        const float to[3] = { destination[0] / kUnitsPerMetre - a.self->origin_x, destination[1] / kUnitsPerMetre, destination[2] / kUnitsPerMetre - a.self->origin_z };
        float pts[md::world::kSliceMaxWaypoints][3];
        PathEnd end = PathEnd::kGoal;
        const int n = a.path.find(a.path.ctx, a.ch->pos, to, pts, md::world::kSliceMaxWaypoints, busy, end);
        if (n <= 0) return false;
        a.ch->cap = md::world::MoveSpeedCap(a.slow ? 0 : 1, a.ch->cap, a.ch->walk_cap);
        for (int k = 0; k < n; ++k) for (int c = 0; c < 3; ++c) a.ch->wps[k][c] = pts[k][c];
        a.ch->nwp = n; a.ch->wp = 0; a.ch->moving = true;
        a.end = end;
        return true;
    }

    static void RequestPath(void* ctx, const float* destination, int) {
        Agent& a = A(ctx);
        bool busy = false;
        a.nearest = 1e30f;
        if (!TakePath(a, destination, busy)) {
            Halt(a);
            a.mv.path_busy = busy ? 0 : 1;
            a.mv.path_state = 0;
            return;
        }
        a.walking = true; a.mv.moving = true; a.mv.path_busy = 1; a.mv.path_state = 1;
    }

    static Mover MakeMover(Agent& a) {
        Mover m;
        m.ctx = &a;
        m.stopped = [](void* c) { return A(c).mv.Stopped(); };
        m.stop = [](void* c) { Halt(A(c)); };
        m.prepare = [](void* c) {
            Agent& x = A(c);
            Halt(x);
            for (float& v : x.mv.requested) v = 0.f;
            x.mv.mode = 0;
        };
        m.arrived = [](void* c) { return A(c).mv.Arrived(); };
        m.go = [](void* c, const float* point) {
            Agent& x = A(c);
            MoveWorld w;
            w.ctx = c;
            w.same_region = [](void*, const float*) { return true; };   // our path search takes the whole way
            w.request_path = RequestPath;
            x.mv.SetDestination(w, point, 0);
        };
        m.walking = [](void* c) { return A(c).mv.moving; };
        m.at_point = [](void* c, const float* point) { return A(c).mv.AtPoint(point); };
        return m;
    }

    static PlanWorld MakeWorld(Agent& a) {
        PlanWorld w;
        w.ctx = &a;
        w.met = [](void* c, int key, int) {
            if (key != kKeyAtLocation) return true;   // declared: the conditions of the move order hold
            const Agent& x = A(c);
            return x.ts.HasTask() && x.mv.AtPoint(x.ts.Task().point);
        };
        w.score = [](void*, int) { return 10.f; };
        return w;
    }

    Planner planner_;
    Agent agent_[md::world::kSliceMaxChars];
};

}  // namespace md::ai

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC pop_options
#endif
