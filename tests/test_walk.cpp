// Written by tools_private/research/walk_test_gen.py: short sequences with the numbers the original's walk function gives on the same declared body
// (a body that moves by velocity * dt * pass, and steering that answers fixed vectors). Do not edit the numbers by hand.
#include <gtest/gtest.h>
#include <string>
#include "../game/src/ai/walk.h"

namespace {
using md::ai::Walk;
using md::ai::WalkBody;
using md::ai::WalkVec;

struct Body : WalkBody {
    WalkVec pos{ 100.f, 50.f, 200.f }, vel, goal{ 100.f, 50.f, 200.f }, forward;
    float limit = 0.f, pass = 1.f, wanted = 30.f;
    bool by_owner = false, held = false;
    std::string calls;
    void Note(const char* c) { if (!calls.empty()) calls += ' '; calls += c; }
    WalkVec Dir() const {
        const double n = std::sqrt((double)vel.x * vel.x + (double)vel.y * vel.y + (double)vel.z * vel.z);
        if (!(n > 0)) return {};
        return { (float)(vel.x / n), (float)(vel.y / n), (float)(vel.z / n) };
    }
    void Move(float dt) {
        auto one = [&](float p, float v) { const float vd = v * dt; return p + vd * pass; };
        pos = { one(pos.x, vel.x), one(pos.y, vel.y), one(pos.z, vel.z) };
    }
    WalkVec Position() override { Note("get_pos"); return pos; }
    WalkVec Velocity() override { Note("get_vel"); return vel; }
    WalkVec Direction() override { Note("get_dir"); return Dir(); }
    WalkVec Heading() override { Note("get_heading"); return Dir(); }
    void SpeedLimit(float v) override { limit = v; Note("limit"); }
    void Flag(bool) override { Note("flag"); }
    void SetVelocity(const WalkVec& v) override { vel = v; Note("set_vel"); }
    void Step(float dt) override { Move(dt); Note("step"); }
    void PathStep(float dt) override {
        const WalkVec d = goal - pos;
        const double n = std::sqrt((double)d.x * d.x + (double)d.y * d.y + (double)d.z * d.z);
        if (n > 0) {
            const float to_goal = (float)(n / (double)dt), speed = to_goal < limit ? to_goal : limit;
            auto one = [&](float c) { const float u = (float)(c / n); return u * speed; };
            vel = { one(d.x), one(d.y), one(d.z) };
        }
        Move(dt); Note("path_step");
    }
    void Drive(const WalkVec& v, float) override { vel = v; Note("drive"); }
    void Nudge() override { Note("nudge"); }
    void MoveTo(const WalkVec& t, int) override { goal = t; Note("move_to"); }
    bool Held() override { return held; }
    bool SteerByOwner() override { Note("owner+368"); return by_owner; }
    bool Fighting() override { return false; }
    float WantedSpeed() override { Note("wanted"); return wanted; }
    WalkVec SteerPlain(float, const WalkVec&, const WalkVec&, bool, bool, float) override { Note("steer_a"); return { 0.5f, 0.f, 0.25f }; }
    WalkVec SteerAround(float, const WalkVec&, const WalkVec&, bool, bool, float) override { Note("steer_b"); return { 0.5f, 0.f, 0.25f }; }
    WalkVec SteerExtra(const WalkVec&, const WalkVec&) override { Note("steer_add"); return { 0.1f, 0.f, -0.1f }; }
    void SteerDone(const WalkVec&, bool) override { Note("steer_done"); }
    void AfterStep() override { Note("f160"); }
    void Animate(float, bool second) override { if (second) { Note("sub"); Note("sub"); } Note("anim_speed"); if (second) Note("anim_b"); }
    void Face(const WalkVec&, const WalkVec&) override { Note("heading"); }
    void Forward(const WalkVec& at) override { forward = at; Note("forward"); }
    void Moved() override { Note("df80"); }
    void Report(float) override { Note("stat"); }
};

struct Rig {
    Walk w;
    Body b;
    Rig(float max_speed, float steer_cap) { w.max_speed = w.terrain_speed = max_speed; w.steer_cap = steer_cap; }
    // one tick of 0.25 s; the numbers: speed, facing x z, body x z, forward x z
    void Expect(float speed, float fx, float fz, float px, float pz, float ax, float az, bool moving, const char* calls) {
        b.calls.clear(); b.forward = WalkVec{};
        w.position = b.pos;
        w.Tick(b, 0.25f, 0.25f, 0.f);
        EXPECT_EQ(w.speed, speed); EXPECT_EQ(w.moving, moving);
        EXPECT_EQ(w.facing.x, fx); EXPECT_EQ(w.facing.z, fz);
        EXPECT_EQ(b.pos.x, px); EXPECT_EQ(b.pos.z, pz);
        EXPECT_EQ(b.forward.x, ax); EXPECT_EQ(b.forward.z, az);
        EXPECT_EQ(b.calls, std::string(calls));
    }
};

TEST(Walk, OnAPath) {
    Rig r(55.0f, 1000.0f);

    r.w.target = WalkVec{ 160.0f, 50.0f, 200.0f }; r.b.goal = r.w.target;
    r.Expect(55.0f, 1.0f, 0.0f, 113.75f, 200.0f, 127.5f, 200.0f, true, "get_pos limit flag path_step f160 get_pos get_dir sub sub anim_speed anim_b heading forward df80 stat");
    r.Expect(55.0f, 1.0f, 0.0f, 127.5f, 200.0f, 141.25f, 200.0f, true, "get_pos limit flag path_step f160 get_pos get_dir sub sub anim_speed anim_b heading forward df80 stat");
    r.w.path_turning = 11;
    r.Expect(55.0f, 1.0f, 0.0f, 141.25f, 200.0f, 155.0f, 200.0f, true, "get_pos limit flag path_step f160 get_pos get_heading sub sub anim_speed anim_b heading forward df80 stat");
    r.w.target = WalkVec{ 100.0f, 50.0f, 260.0f }; r.b.goal = r.w.target;
    r.Expect(55.0000038f, -0.566528857f, 0.824041903f, 133.460236f, 211.330582f, 125.670471f, 222.661163f, true, "get_pos limit flag path_step f160 get_pos get_heading sub sub anim_speed anim_b heading forward df80 stat");
    r.b.pass = 0.5f;
    r.Expect(27.4999752f, -0.566528916f, 0.824041843f, 129.565353f, 216.995865f, 125.670471f, 222.661148f, true, "get_pos limit flag path_step f160 get_pos get_heading sub sub anim_speed anim_b heading forward df80 stat");
    r.b.held = 1;
    r.Expect(0.0f, -0.566528916f, 0.824041843f, 129.565353f, 216.995865f, 129.565353f, 216.995865f, false, "get_pos limit flag set_vel step get_vel f160 anim_speed heading forward stat");
    r.b.held = 0;
    r.Expect(27.4999924f, -0.566528976f, 0.824041843f, 125.670464f, 222.661148f, 121.775574f, 228.326431f, true, "get_pos limit flag path_step f160 get_pos get_heading sub sub anim_speed anim_b heading forward df80 stat");
    r.w.path_state = 6;
    r.Expect(27.4999752f, -0.566528857f, 0.824041903f, 121.775581f, 228.326431f, 117.880699f, 233.991714f, true, "get_pos limit move_to flag path_step f160 get_pos get_heading sub sub anim_speed anim_b heading forward df80 stat");
}

TEST(Walk, PushedFromOutside) {
    Rig r(55.0f, 1000.0f);

    r.w.target = WalkVec{ 160.0f, 50.0f, 200.0f }; r.b.goal = r.w.target;
    r.Expect(55.0f, 1.0f, 0.0f, 113.75f, 200.0f, 127.5f, 200.0f, true, "get_pos limit flag path_step f160 get_pos get_dir sub sub anim_speed anim_b heading forward df80 stat");
    r.w.pushed = 1; r.w.external = WalkVec{ 0.5f, 0.0f, -0.25f };
    r.Expect(2.23606801f, 1.0f, 0.0f, 114.25f, 199.75f, 113.75f, 200.0f, false, "get_pos limit flag set_vel step get_vel f160 anim_speed heading forward df80 stat");
    r.Expect(2.23606801f, 1.0f, 0.0f, 114.75f, 199.5f, 114.25f, 199.75f, false, "get_pos limit flag set_vel step get_vel f160 anim_speed heading forward df80 stat");
    r.w.pushed = 0;
    r.Expect(55.0000038f, 0.999938965f, 0.011049048f, 128.499161f, 199.651932f, 142.248322f, 199.803864f, true, "get_pos limit flag path_step f160 get_pos get_dir sub sub anim_speed anim_b heading forward df80 stat");
}

TEST(Walk, Driven) {
    Rig r(55.0f, 1000.0f);

    r.w.state = 2; r.w.drive = WalkVec{ 30.0f, 0.0f, 10.0f }; r.w.step_limit = 5.0f;
    r.Expect(31.622776f, 0.948683381f, 0.316227794f, 104.743416f, 201.581146f, 115.0f, 205.0f, true, "get_pos limit flag drive get_vel step get_pos f160 get_vel sub sub anim_speed anim_b heading forward df80 stat");
    r.Expect(31.622776f, 0.948683381f, 0.316227794f, 109.486832f, 203.162292f, 119.743416f, 206.581146f, true, "get_pos limit flag drive get_vel step get_pos f160 get_vel sub sub anim_speed anim_b heading forward df80 stat");
    r.w.drive = WalkVec{ 40.0f, 0.0f, 0.0f };
    r.Expect(40.0f, 1.0f, 0.0f, 114.486832f, 203.162292f, 129.486832f, 203.162292f, true, "get_pos limit flag drive get_vel step get_pos f160 get_vel sub sub anim_speed anim_b heading forward df80 stat");
    r.b.pass = 0.05f;
    r.Expect(0.0f, 1.0f, 0.0f, 114.736832f, 203.162292f, 134.486832f, 203.162292f, false, "get_pos limit flag drive get_vel step get_pos sub sub anim_speed anim_b heading forward stat");
    r.Expect(40.0f, 1.0f, 0.0f, 114.986832f, 203.162292f, 134.736832f, 203.162292f, true, "get_pos limit flag drive get_vel step get_pos f160 get_vel sub sub anim_speed anim_b heading forward df80 stat");
    r.b.pass = 1.0f; r.w.drive = WalkVec{ 0.02f, 0.0f, 0.0f };
    r.Expect(0.0f, 1.0f, 0.0f, 114.991829f, 203.162292f, 134.986832f, 203.162292f, false, "get_pos limit flag drive get_vel step get_pos sub sub anim_speed anim_b heading forward stat");
}

TEST(Walk, Steered) {
    Rig r(55.0f, 12.0f);

    r.w.state = 1;
    r.Expect(12.0000067f, 0.0f, 0.0f, 102.910431f, 200.7276f, 100.0f, 200.0f, false, "get_pos limit flag owner+368 wanted steer_b steer_add wanted set_vel step get_pos owner+368 steer_done f160 forward heading df80 stat");
    r.Expect(12.0000067f, 0.0f, 0.0f, 105.820862f, 201.4552f, 102.910431f, 200.7276f, false, "get_pos limit flag owner+368 wanted steer_b steer_add wanted set_vel step get_pos owner+368 steer_done f160 forward heading df80 stat");
    r.b.by_owner = 1;
    r.Expect(0.559017003f, 0.0f, 0.0f, 105.945862f, 201.5177f, 105.820862f, 201.4552f, false, "get_pos limit flag owner+368 wanted steer_a set_vel step get_pos owner+368 steer_done f160 forward heading df80 stat");
    r.b.pass = 0.0f;
    r.Expect(0.0f, 0.0f, 0.0f, 105.945862f, 201.5177f, 105.945862f, 201.5177f, false, "get_pos limit flag owner+368 wanted steer_a set_vel step get_pos owner+368 steer_done f160 forward heading stat");
    r.b.pass = 1.0f; r.b.wanted = 5.0f;
    r.Expect(0.559017003f, 0.0f, 0.0f, 106.070862f, 201.5802f, 105.945862f, 201.5177f, false, "get_pos limit flag owner+368 wanted steer_a set_vel step get_pos owner+368 steer_done f160 forward heading df80 stat");
}

TEST(Walk, OtherStateOnlyReports) {
    Rig r(55.0f, 1000.0f);

    r.w.target = WalkVec{ 160.0f, 50.0f, 200.0f }; r.b.goal = r.w.target;
    r.Expect(55.0f, 1.0f, 0.0f, 113.75f, 200.0f, 127.5f, 200.0f, true, "get_pos limit flag path_step f160 get_pos get_dir sub sub anim_speed anim_b heading forward df80 stat");
    r.Expect(55.0f, 1.0f, 0.0f, 127.5f, 200.0f, 141.25f, 200.0f, true, "get_pos limit flag path_step f160 get_pos get_dir sub sub anim_speed anim_b heading forward df80 stat");
    r.w.state = 3;
    r.Expect(55.0f, 1.0f, 0.0f, 127.5f, 200.0f, 0.0f, 0.0f, true, "get_pos limit df80 stat");
    r.Expect(55.0f, 1.0f, 0.0f, 127.5f, 200.0f, 0.0f, 0.0f, true, "get_pos limit df80 stat");
}

}  // namespace
