#pragma once
// The order queue of one character's task manager, as the original installs an order into it (AI slice 1, row A2; contract and addresses in the private docs).
// Behaviour fixed by vectors from the original's own install function (private tools_private/research/planner_vectors.py), the same cases as tools/tests/test_order_queue.cpp.
// Slice 1 has the move order only. Orders that stand (a separate list, chosen by a flag of the order's type that the move order does not have) are not ported.
#include <cstdint>

#ifndef MD_PORTED_LOGIC
#error "ported game logic: list the including file in md_ported_logic() (tools/cmake/ported_logic.cmake)"
#endif

namespace md::ai {

inline constexpr int kOrderMove = 0x1d;

struct Target {   // what an order points at; kind 0xb is «nothing»
    uint32_t kind = 0xb; uint64_t id = 0; uint32_t serial = 0;
    bool operator==(const Target& o) const { return kind == o.kind && id == o.id && serial == o.serial; }
};

struct Order { int type = 0; float point[3] = { 0.f, 0.f, 0.f }; Target target; };

class OrderQueue {
public:
    static constexpr int MAX = 64;   // DEVIATION: the original's queue has no limit (40 queued orders stay 40); ours is a fixed array and refuses the 65th

    // «replace» clears the queue first (a plain order); without it the order goes to the end (shift). false = nothing was added.
    bool Install(int type, const Target& target, const float point[3], bool replace) {
        if (replace) Clear();
        // The zero vector means «no point»: such an order is dropped when any order of the same type and target is already queued, whatever its point.
        if (point[0] == 0.f && point[1] == 0.f && point[2] == 0.f)
            for (int i = 0; i < n_; ++i) if (q_[i].type == type && q_[i].target == target) return false;
        if (n_ >= MAX) return false;
        Order& o = q_[n_++];
        o.type = type; o.target = target; o.point[0] = point[0]; o.point[1] = point[1]; o.point[2] = point[2];
        replan_ = true;   // the planner looks again on its next run; the running task is not stopped here
        return true;
    }
    void Clear() { n_ = 0; replan_ = true; }
    void PopFront() {
        if (n_ == 0) return;
        for (int i = 1; i < n_; ++i) q_[i - 1] = q_[i];
        --n_;   // an order that is done leaves quietly: whoever ended it asks for the new plan
    }

    int Count() const { return n_; }
    const Order& At(int i) const { return q_[i]; }
    bool TakeReplan() { const bool r = replan_; replan_ = false; return r; }

private:
    Order q_[MAX];
    int n_ = 0;
    bool replan_ = false;
};

}  // namespace md::ai
