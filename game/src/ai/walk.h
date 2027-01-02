#pragma once
// The per-frame walk of one character, as the original runs it around its physics proxy (AI slice 1, the walk row; contract and addresses in the private docs).
// Behaviour fixed by sequences from the original's own function (private tools_private/research/walk_emu.py); test_walk.cpp holds some of them.
// Not here: the physics proxy itself, steering, road routes (an order's walk has none), animation and the body's own systems: they are asked of WalkBody.
// Values are single precision, as in the original; the order of the calls into WalkBody is the original's.
#include <cmath>

// No fused multiply-add here: the original rounds after each operation, and a «a*b - c» fused by our compiler turns two equal readings into a small speed.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC push_options
#pragma GCC optimize("fp-contract=off")
#endif

namespace md::ai {

struct WalkVec { float x = 0.f, y = 0.f, z = 0.f; };
inline WalkVec operator+(const WalkVec& a, const WalkVec& b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline WalkVec operator-(const WalkVec& a, const WalkVec& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline WalkVec operator*(const WalkVec& a, float f) { return { a.x * f, a.y * f, a.z * f }; }
inline bool operator!=(const WalkVec& a, const WalkVec& b) { return a.x != b.x || a.y != b.y || a.z != b.z; }
inline float WalkLength(const WalkVec& v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
inline WalkVec WalkDivide(const WalkVec& v, float d) { return v * (1.f / d); }   // as the original's vector division: by the inverse

// The physics proxy, the steering and the body around the walk.
struct WalkBody {
    virtual ~WalkBody() = default;
    virtual WalkVec Position() = 0;
    virtual WalkVec Velocity() = 0;
    virtual WalkVec Direction() = 0;
    virtual WalkVec Heading() = 0;
    virtual void SpeedLimit(float limit) = 0;
    virtual void Flag(bool on) = 0;
    virtual void SetVelocity(const WalkVec& v) = 0;
    virtual void Step(float dt) = 0;                                      // move by the velocity
    virtual void PathStep(float dt) = 0;                                  // move along the path
    virtual void Drive(const WalkVec& wanted, float dt) = 0;              // turn towards a wanted velocity
    virtual void Nudge() = 0;                                             // held at an edge of the loaded ground
    virtual void MoveTo(const WalkVec& target, int mode) = 0;             // the path request
    virtual bool Held() = 0;                                              // something holds the character where it is
    virtual bool SteerByOwner() = 0;                                      // which of the two steering rules applies
    virtual bool Fighting() = 0;
    virtual float WantedSpeed() = 0;
    virtual WalkVec SteerPlain(float dt, const WalkVec& at, const WalkVec& facing, bool moving, bool fighting, float wanted) = 0;
    virtual WalkVec SteerAround(float dt, const WalkVec& at, const WalkVec& facing, bool moving, bool fighting, float wanted) = 0;
    virtual WalkVec SteerExtra(const WalkVec& at, const WalkVec& facing) = 0;
    virtual void SteerDone(const WalkVec& velocity, bool by_owner) = 0;
    virtual void AfterStep() = 0;
    virtual void Animate(float speed, bool second) = 0;                    // second: the walking states also run the second animation step
    virtual void Face(const WalkVec& at, const WalkVec& facing) = 0;
    virtual void Forward(const WalkVec& at) = 0;                           // where the body is drawn towards
    virtual void Moved() = 0;                                              // runs when the speed is above zero
    virtual void Report(float speed) = 0;                                  // the «movement speed» statistic
};

struct Walk {
    WalkVec position;            // of the body, set before the tick
    WalkVec velocity, facing;
    WalkVec target;              // of the last path request
    WalkVec across;              // the target across an edge, while pending
    WalkVec external, drive;     // velocity from outside (a push); wanted velocity in the driven state
    float speed = 0.f, max_speed = 0.f, terrain_speed = 0.f;
    float step_limit = 0.f;      // longest distance of one driven step
    float steer_cap = 0.f;       // longest steering velocity
    int state = 0;               // 0 = on a path, 1 = steered, 2 = driven
    bool moving = false, pending = false, pushed = false, small_steps = false, on_terrain = false;
    int path_kind = 0, path_state = 0, path_turning = 0;   // the proxy's path fields: +0x88, +0x90, +0xc0

    // frame_dt: the game's step (scaled by the game speed, never zero or less), read for the position the body is drawn towards.
    void Tick(WalkBody& b, float dt, float frame_dt, float terrain_now) {
        const WalkVec before = b.Position();
        const WalkVec at = position;
        if (on_terrain) terrain_speed = terrain_now;
        b.SpeedLimit(terrain_speed > max_speed ? max_speed : terrain_speed);
        if (pushed || b.Held()) {
            moving = false;
            b.Flag(true);
            b.SetVelocity(WalkDivide(external, dt));
            b.Step(dt);
            velocity = b.Velocity();
            speed = WalkLength(velocity);
            b.AfterStep();
            b.Animate(0.f, false);
            b.Face(position, facing);
            b.Forward(position);
        } else if (state == 2) {
            Driven(b, dt, frame_dt, at);
        } else if (state == 1) {
            Steered(b, dt, before);
        } else if (state == 0) {
            OnPath(b, dt, frame_dt, before, at);
        }
        if (speed > 0.f) b.Moved();
        b.Report(speed);
    }

private:
    void Driven(WalkBody& b, float dt, float frame_dt, const WalkVec& at) {
        b.Flag(true);
        b.Drive(drive, dt);
        const float v = WalkLength(b.Velocity());
        b.Step(dt * v > step_limit ? step_limit / v : dt);
        const WalkVec q = b.Position();
        const float dx = at.x - q.x, dz = at.z - q.z;
        const float moved2 = dz * dz + dx * dx;
        const float least = static_cast<float>(static_cast<double>(dt * speed) * 0.2);
        if (std::pow(least, 2.0f) < moved2) {
            b.AfterStep();
            velocity = b.Velocity();
            speed = WalkLength(velocity);
            if (static_cast<double>(speed) > 0.1) facing = WalkDivide(velocity, speed);
            moving = static_cast<double>(speed) > 0.1;
        } else {
            speed = 0.f;
            moving = false;
        }
        b.Animate(speed, true);
        b.Face(position, facing);
        b.Forward(at + velocity * frame_dt * 2.0f);
    }

    void Steered(WalkBody& b, float dt, const WalkVec& before) {
        b.Flag(true);
        drive = WalkVec{};
        if (b.SteerByOwner()) {
            const float wanted = b.WantedSpeed();
            const bool fighting = b.Fighting();
            drive = b.SteerPlain(dt, position, facing, moving, fighting, wanted);
        } else {
            const bool fighting = b.Fighting();   // the original also asks whether the group leader is far (its flag for that is off here)
            const float wanted = b.WantedSpeed();
            drive = b.SteerAround(dt, position, facing, moving, fighting, wanted);
            drive = drive + b.SteerExtra(position, facing);
            drive = drive * b.WantedSpeed();
        }
        const float n = WalkLength(drive);
        if (n > steer_cap) drive = drive * (steer_cap / n);
        b.SetVelocity(drive);
        b.Step(dt);
        velocity = b.Position() - before;
        if (dt > 0.f) velocity = WalkDivide(velocity, dt);
        speed = WalkLength(velocity);
        b.SteerDone(velocity, b.SteerByOwner());
        b.AfterStep();
        b.Forward(position);
        b.Face(position, facing);
    }

    void OnPath(WalkBody& b, float dt, float frame_dt, const WalkVec& before, const WalkVec& at) {
        const bool edge = pending && path_state != 4 && (path_kind == 0 || path_kind == 1);
        if (pending && !edge) {
            const float dx = position.x - across.x, dz = position.z - across.z;
            if (10.0f > dz * dz + dx * dx) b.Nudge();
        }
        if (edge || path_state == 6) {   // the same request once more, with the stored target hidden during the call
            const WalkVec goal = target;
            target = WalkVec{};
            b.MoveTo(goal, 1);
            target = goal;
        }
        if (b.Held()) {
            b.SetVelocity(WalkVec{});
            b.SpeedLimit(0.f);
        }
        b.Flag(false);
        if (small_steps && 0.5f > dt) b.Step(dt);
        else b.PathStep(dt);
        b.AfterStep();
        velocity = b.Position() - before;
        if (velocity.x == 0.f && velocity.z == 0.f) velocity.y = 0.f;
        if (dt > 0.f) velocity = WalkDivide(velocity, dt);
        speed = WalkLength(velocity);
        if (b.Held()) {
            speed = 0.f;
            velocity = WalkVec{};
        } else if (speed > 4.0f && path_turning == 0xb) {
            facing = b.Heading();
        } else {
            const WalkVec d = b.Direction();
            if (d != WalkVec{}) {
                const float len = WalkLength(d);
                facing = len > 0.f ? WalkDivide(d, len) : d;
            }
        }
        moving = speed > 0.f;
        b.Animate(speed, true);
        b.Face(position, facing);
        b.Forward(at + velocity * frame_dt * 2.0f);
    }
};

}  // namespace md::ai

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC pop_options
#endif
