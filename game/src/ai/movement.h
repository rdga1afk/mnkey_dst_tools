#pragma once
// The movement of one character as the task layer sees it: a new destination, «arrived», «stopped» (AI slice 1, row A5; contract and addresses in the private docs).
// Behaviour fixed by vectors from the original's own functions (private tools_private/research/planner_move.py), the same cases as tools/tests/test_movement.cpp.
// Not here: the walk itself (steering, speed over time, physics), and the path search, which is asked through MoveWorld (our navigation replaces the original's).
#include <cmath>

#ifndef MD_PORTED_LOGIC
#error "ported game logic: list the including file in md_ported_logic() (tools/cmake/ported_logic.cmake)"
#endif

namespace md::ai {

struct MoveWorld {
    void* ctx = nullptr;
    bool (*area_allowed)(void* ctx, const float* target) = nullptr;                          // false: the target lies where nothing is known
    bool (*same_region)(void* ctx, const float* target) = nullptr;                           // the target is on the character's own piece of ground
    void (*slide)(void* ctx, const float* from, const float* target, float offset, float* out) = nullptr;   // the point towards the target this side of the edge, tried at a side offset
    bool (*takes_roads)(void* ctx) = nullptr;                                                // a character that plans long walks over the roads
    bool (*road_route)(void* ctx, const float* target) = nullptr;                            // true: the roads took the request
    bool (*edge_fallback)(void* ctx, const float* target) = nullptr;                         // the edge stayed too high for 17 tries; true: another way was found
    bool (*forced_run)(void* ctx) = nullptr;
    void (*request_path)(void* ctx, const float* destination, int mode) = nullptr;
};

class Movement {
public:
    float position[3] = { 0.f, 0.f, 0.f };
    float requested[3] = { 0.f, 0.f, 0.f };     // the last target asked for
    float destination[3] = { 0.f, 0.f, 0.f };   // what the path search was given
    bool has_path = true;                       // the path object exists
    int path_busy = 0;                          // set by the path search
    int path_state = 0;                         // 3 = at the end of the path
    bool moving = false;
    bool pending = false;                       // the target is across an edge; points this side of it are being tried
    int tries = 0;
    int mode = 0;

    // A new target. Small changes of a target already being walked to are not passed on.
    void SetDestination(const MoveWorld& w, const float* target, int request_mode) {
        mode = 0;
        if (!has_path) return;
        if (Dist2(target, position) < 1.f) return;   // already there
        if (!pending || IsZero(requested)) {
            if ((path_busy != 0 || path_state == 3 || path_state == 4) && Dist2(requested, target) < 4.f) return;
        } else {
            if (Dist2(requested, target) <= 4.f) return;
            tries = 0;
            pending = false;
        }
        if (w.area_allowed && !w.area_allowed(w.ctx, target)) return;
        if (w.takes_roads && w.takes_roads(w.ctx) && Dist2(position, target) > 1000000.f && w.road_route(w.ctx, target)) return;
        if (w.same_region(w.ctx, target)) {
            Copy(destination, target);
            pending = false;
            tries = 0;
            Request(w, request_mode);
        } else if (!AcrossEdge(w, target, request_mode)) {
            return;
        }
        Copy(requested, target);
    }

    // What the move task calls «arrived».
    bool Arrived() const {
        if (!has_path || mode != 0 || path_state != 3) return false;
        return !(pending && tries < 16);
    }

    // What the move task calls «stopped»: no way to go on.
    bool Stopped() const {
        if (!has_path) return true;
        return path_busy == 1 && !moving && !pending;
    }

    // Is the character at this point? A movement that says it has stopped counts as there; otherwise within 12 across and 20 up or down.
    bool AtPoint(const float* point) const {
        if (IsZero(point)) return false;
        if (Stopped()) return true;
        const float x = point[0] - position[0];
        const float z = point[2] - position[2];
        return x * x + z * z < 144.f && std::fabs(point[1] - position[1]) < 20.f;
    }

private:
    static bool IsZero(const float* p) { return p[0] == 0.f && p[1] == 0.f && p[2] == 0.f; }
    static void Copy(float* to, const float* from) { to[0] = from[0]; to[1] = from[1]; to[2] = from[2]; }
    static float Dist2(const float* a, const float* b) {
        const float x = a[0] - b[0];
        const float y = a[1] - b[1];
        const float z = a[2] - b[2];
        return x * x + y * y + z * z;
    }

    void Request(const MoveWorld& w, int request_mode) {
        if (w.forced_run && w.forced_run(w.ctx)) request_mode = 2;
        w.request_path(w.ctx, destination, request_mode);
    }

    // The target is on other ground. false = give up without remembering the target.
    bool AcrossEdge(const MoveWorld& w, const float* target, int request_mode) {
        float offset = 0.f;
        if (!pending) {
            pending = true;
        } else if (path_state == 3) {   // tried and came to its end: try further to the side, left and right in turn
            ++tries;
            if (tries > 16) {
                if (tries == 17 && w.edge_fallback && w.edge_fallback(w.ctx, target)) tries = 0;
                return false;
            }
            const int side = (tries & 1) ? 100 : -100;
            offset = static_cast<float>(static_cast<double>(side * tries) * (static_cast<double>(tries) * 0.2 + 1.0));
        } else if (path_state != 1 || (path_busy != 1 && path_busy != 0)) {
            Request(w, request_mode);
            return true;
        } else {
            float probe[3];
            w.slide(w.ctx, position, target, static_cast<float>(tries * 100 + ((tries & 1) ? 1 : -1)), probe);
            if (Dist2(probe, destination) <= 40.f) return true;
            tries = 0;
        }
        float out[3];
        w.slide(w.ctx, position, target, offset, out);
        Copy(destination, out);
        Request(w, request_mode);
        return true;
    }
};

}  // namespace md::ai
