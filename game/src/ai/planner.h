#pragma once
// The planner of one character: a queued order becomes a plan, as the original's best-first search does it (AI slice 1, row A3; contract and addresses in the private docs).
// Behaviour fixed by vectors from the original's own planner (private tools_private/research/planner_plan.py), the same cases as tools/tests/test_planner.cpp.
// The plan is a tree searched for paths: a node is an order type with a target and a point; each unmet condition of a node gets one child per order type that makes it true.
// What is true in the world, the scores and what a finder finds are asked of PlanWorld: this file holds only the search.
#include "order_queue.h"
#include "planner_table.h"

#ifndef MD_PORTED_LOGIC
#error "ported game logic: list the including file in md_ported_logic() (tools/cmake/ported_logic.cmake)"
#endif

namespace md::ai {

inline constexpr int kOrderNone = 0x68;   // stands for «nothing can make this true»: the only node with the zero point

struct PlanWorld {
    void* ctx = nullptr;
    bool (*met)(void* ctx, int key, int wanted) = nullptr;           // is the condition true now
    float (*score)(void* ctx, int type) = nullptr;                   // the order type's own score; not above 0 = not to be done
    Target (*find)(void* ctx, int type, const Target& in) = nullptr; // for types that look for their target; kind 0xb = nothing found
    bool restricted_barred = false;                                  // the character may not use the «restricted» types
};

struct PlanStep { int type = 0; float point[3] = { 0.f, 0.f, 0.f }; Target target; Target found; };

class Planner {
public:
    static constexpr int MAX_NODES = 512;   // DEVIATION: the original's search has no limit; a search that needs more nodes gives an empty plan (random worlds reached 186)
    static constexpr int MAX_SLOTS = 7;     // the extra condition and up to six others
    static constexpr int MAX_CHILD = 8;     // up to seven makers of one condition, or the «nothing» node

    // Plans one queued order. Returns the score carried along the path to the last node that became a task; 0 = no plan.
    float Plan(const PlanWorld& world, const Order& order) {
        world_ = &world; n_ = 0; n_dup_ = 0; n_out_ = 0; n_steps_ = 0; full_ = false;
        const int start = Create(order.type, order.target, order.point);
        if (start < 0) return 0.f;
        if (!Search(start) || full_) return 0.f;
        float low = 10.f;
        for (int i = 0; i < n_out_; ++i) {
            if (node_[out_[i]].score < low) {
                low = node_[out_[i]].score;
            }
        }
        if (n_out_ == 0 || !(low > 0.f)) return 0.f;   // one node that scores nothing drops the whole plan
        for (int i = 0; i < n_out_; ++i) {
            const Node& nd = node_[out_[i]];
            if (!nd.in_plan) continue;
            low = nd.path;
            PlanStep& s = step_[n_steps_++];
            s.type = nd.type; s.target = nd.target; s.found = nd.found;
            s.point[0] = nd.point[0]; s.point[1] = nd.point[1]; s.point[2] = nd.point[2];
        }
        return low;
    }

    int Steps() const { return n_steps_; }
    const PlanStep& Step(int i) const { return step_[i]; }   // in the order the tasks are queued: what has to be done first comes first in each path
    bool Overflow() const { return full_; }                  // the search needed more room than our arrays have
    int Nodes() const { return n_; }                         // the nodes in the order they were built (for tests)
    int NodeType(int i) const { return node_[i].type; }
    const float* NodePoint(int i) const { return node_[i].point; }

private:
    struct Node {
        int type; bool in_plan; Target target; Target found; float point[3]; float score; float path; int parent;
        int n_slots; bool present[MAX_SLOTS]; int n_child[MAX_SLOTS]; int child[MAX_SLOTS][MAX_CHILD];
    };

    static const OrderType* TypeOf(int id) {
        for (const OrderType& t : kOrderTypes) {
            if (t.id == id) return &t;
        }
        return nullptr;
    }
    static const Makers* MakersOf(const Cond& c) {
        for (const Makers& m : kMakers) {
            if (m.cond.key == c.key && m.cond.wanted == c.wanted) return &m;
        }
        return nullptr;
    }
    static Cond CondOf(const OrderType& t, int slot) { return slot == 0 ? t.extra : t.conds[slot - 1]; }   // slot 0 is the extra condition

    bool Met(const Cond& c) const { return world_->met(world_->ctx, c.key, c.wanted); }
    Target Find(int type, const Target& in) const { return world_->find ? world_->find(world_->ctx, type, in) : Target{}; }

    bool Same(const Node& a, int type, const Target& target, const float* point) const {
        return a.type == type && a.target == target && a.point[0] == point[0] && a.point[1] == point[1] && a.point[2] == point[2];
    }

    int Append(int type, bool in_plan, const Target& target, const float* point) {
        if (n_ >= MAX_NODES) { full_ = true; return -1; }
        Node& nd = node_[n_];
        nd.type = type; nd.in_plan = in_plan; nd.target = target; nd.found = Target{};
        nd.point[0] = point[0]; nd.point[1] = point[1]; nd.point[2] = point[2];
        nd.score = world_->score(world_->ctx, type); nd.path = nd.score; nd.parent = -1; nd.n_slots = 0;
        for (int s = 0; s < MAX_SLOTS; ++s) { nd.present[s] = false; nd.n_child[s] = 0; }
        return n_++;
    }

    // A node for (type, target, point) with its children. Equal nodes are built anew up to a few times, then the first one is used again: that ends the cycles.
    int Create(int type, const Target& target, const float* point) {
        const OrderType* t = TypeOf(type);
        if (!t || full_) return -1;
        bool seen = false;
        for (int i = 0; i < n_; ++i) {
            if (!Same(node_[i], type, target, point)) continue;
            seen = true;
            int copies = 0;
            for (int k = 0; k < n_dup_; ++k) {
                if (Same(node_[dup_[k]], type, node_[i].target, node_[i].point)) ++copies;
            }
            if (copies > 3) return i;
        }
        const int me = Append(type, t->goal || t->extra.key != 0, target, point);
        if (me < 0) return -1;
        if (seen) dup_[n_dup_++] = me;
        if (!(node_[me].score > 0.f)) return -1;
        Expand(me, *t);
        return me;
    }

    void Push(int me, int slot, int child) {
        Node& nd = node_[me];
        if (!nd.present[slot]) { nd.present[slot] = true; ++nd.n_slots; }
        if (nd.n_child[slot] < MAX_CHILD) nd.child[slot][nd.n_child[slot]++] = child;
        else full_ = true;
    }

    void Expand(int me, const OrderType& t) {
        int todo[MAX_SLOTS]; int n_todo = 0;
        if (t.extra.key != 0) todo[n_todo++] = 0;   // the extra condition is not tested here
        for (int i = t.n_conds - 1; i >= 0; --i) {
            if (!Met(t.conds[i])) todo[n_todo++] = i + 1;
        }
        for (int k = 0; k < n_todo && !full_; ++k) {
            const int slot = todo[k];
            const Cond c = CondOf(t, slot);
            Target target = node_[me].target;
            if (slot == 0) { target = t.finder ? Find(t.id, target) : Target{}; node_[me].found = target; }
            bool accepted = false;
            if (const Makers* m = MakersOf(c)) {
                for (int p = 0; p < m->n && !full_; ++p) {
                    const OrderType* mt = TypeOf(m->ids[p]);
                    if (!mt || (mt->restricted && world_->restricted_barred)) continue;
                    if (target.kind == 0xb && mt->needs_target) continue;
                    const float point[3] = { node_[me].point[0], node_[me].point[1], node_[me].point[2] };
                    const int child = Create(mt->id, target, point);
                    if (child >= 0) { Push(me, slot, child); accepted = true; }
                }
            }
            if (!accepted) {
                const float zero[3] = { 0.f, 0.f, 0.f };
                const int none = Append(kOrderNone, false, Target{}, zero);
                if (none >= 0) Push(me, slot, none);
            }
        }
    }

    // Is an equal node already in the output? Two types are never counted as present.
    bool InOutput(int n) const {
        const Node& a = node_[n];
        if (a.type == 1 || a.type == 0x43) return false;
        for (int i = 0; i < n_out_; ++i) {
            if (Same(node_[out_[i]], a.type, a.target, a.point)) return true;
        }
        return false;
    }

    bool DoneBefore(int cur) const {
        const Node& a = node_[cur];
        if (a.type == 1 || a.type == 0x43) return false;
        if (InOutput(cur)) return true;
        int n = a.parent;
        for (int i = 0; i < 50 && n >= 0; ++i) {
            if (n != cur && Same(node_[n], a.type, a.target, a.point)) return true;
            n = node_[n].parent;
            if (n == a.parent) break;
        }
        return false;
    }

    bool Makes(int n, const Cond& c) const {
        const OrderType* t = TypeOf(node_[n].type);
        for (int i = 0; t && i < t->n_effects; ++i) {
            if (t->effects[i].key == c.key && t->effects[i].wanted == c.wanted) return true;
        }
        return false;
    }

    // The conditions of the nodes above `leaf` that the path below them makes true are dropped from their to-do lists.
    void Prune(int leaf) {
        int below = leaf;
        for (int guard = 0; guard < MAX_NODES && node_[below].parent >= 0; ++guard) {
            const int above = node_[below].parent;
            Node& a = node_[above];
            const OrderType* t = TypeOf(a.type);
            for (int s = 0; t && s < MAX_SLOTS; ++s) {
                if (!a.present[s]) continue;
                const Cond c = CondOf(*t, s);
                int x = leaf;
                for (int g = 0; g < MAX_NODES && x >= 0; ++g) {
                    if (Makes(x, c)) { a.present[s] = false; --a.n_slots; break; }
                    if (x == below) break;
                    x = node_[x].parent;
                }
            }
            below = above;
        }
    }

    // The path from `m` to the root (or to a node already planned) joins the output. true = the search is over; else m moves up to the next node with something to do.
    bool Finish(int& m, bool done_before) {
        int path[MAX_NODES]; int n_path = 0;
        int n = m;
        while (node_[n].parent >= 0 && !InOutput(n) && n_path < MAX_NODES) { path[n_path++] = n; n = node_[n].parent; }
        if (!InOutput(n) && n_path < MAX_NODES) path[n_path++] = n;
        for (int i = 0; i < n_path; ++i) {
            if (n_out_ < MAX_NODES) out_[n_out_++] = path[i];
            else full_ = true;
        }
        Prune(m);
        if (done_before) return true;
        int x = m;
        for (int guard = 0; guard < MAX_NODES && node_[x].parent >= 0 && node_[x].n_slots == 0; ++guard) x = node_[x].parent;
        if (node_[x].n_slots != 0) { m = x; return false; }
        return n_out_ > 0;
    }

    static int IndexIn(const int* list, int n, int v) {
        for (int i = 0; i < n; ++i) {
            if (list[i] == v) return i;
        }
        return -1;
    }
    static void Drop(int* list, int& n, int v) {
        const int i = IndexIn(list, n, v);
        if (i < 0) return;
        for (int k = i + 1; k < n; ++k) list[k - 1] = list[k];
        --n;
    }
    static void Add(int* list, int& n, int v) {
        if (IndexIn(list, n, v) < 0 && n < MAX_NODES) list[n++] = v;
    }

    bool Search(int start) {
        const OrderType& st = *TypeOf(node_[start].type);
        if (st.finder && Find(st.id, node_[start].target).kind == 0xb) return false;
        if (!st.finder && Met(st, node_[start])) { out_[n_out_++] = start; return true; }
        int open[MAX_NODES]; int n_open = 0;
        int closed[MAX_NODES]; int n_closed = 0;
        bool found = false; bool closed_hit = false;
        Add(open, n_open, start);
        // The original's loop ends because equal nodes are reused; the step limit only guards our arrays against a mistake of ours.
        for (int steps = 0; n_open > 0 && steps < 4 * MAX_NODES && !full_; ++steps) {
            int best = 0;
            for (int i = 1; i < n_open; ++i) {
                if (node_[open[best]].path + node_[open[best]].score < node_[open[i]].path + node_[open[i]].score) best = i;
            }
            const int cur = open[best];
            Drop(open, n_open, cur);
            const bool again = DoneBefore(cur);
            const OrderType& t = *TypeOf(node_[cur].type);
            int m = cur;
            if ((!t.finder && t.goal && Met(t, node_[cur])) || again) {
                found = true;
                if (Finish(m, again)) return true;
            }
            if (node_[m].n_slots != 0) {
                int list[MAX_CHILD]; int n_list = 0;
                const Node& nm = node_[m];
                for (int k = 1; k <= MAX_SLOTS; ++k) {   // the conditions in their order, the extra one last
                    const int s = k % MAX_SLOTS;
                    if (!nm.present[s]) continue;
                    for (int i = 0; i < nm.n_child[s]; ++i) list[n_list++] = nm.child[s][i];
                    break;
                }
                for (int i = 0; i < n_list; ++i) {
                    const int nb = list[i];
                    if (IndexIn(open, n_open, nb) >= 0) continue;
                    if (IndexIn(closed, n_closed, nb) >= 0) {
                        found = true;
                        if (Finish(m, again)) return true;
                        closed_hit = true;
                        continue;
                    }
                    if (node_[cur].path < node_[nb].path) node_[nb].path = node_[cur].path;
                    node_[nb].parent = cur;
                    Drop(closed, n_closed, nb);
                    Add(open, n_open, nb);
                }
            }
            Drop(open, n_open, m); Add(closed, n_closed, m);
            Drop(open, n_open, cur); Add(closed, n_closed, cur);
        }
        if (found && closed_hit) return true;
        n_out_ = 0;   // no type of this table keeps a partial plan
        return false;
    }

    // Every condition of the type true now (with a finder's target where the extra condition needs one).
    bool Met(const OrderType& t, const Node& nd) const {
        for (int i = 0; i < t.n_conds; ++i) {
            if (!Met(t.conds[i])) return false;
        }
        return t.extra.key == 0 || (nd.target.kind != 0xb && Met(t.extra));
    }

    const PlanWorld* world_ = nullptr;
    Node node_[MAX_NODES];
    int n_ = 0;
    int dup_[MAX_NODES];
    int n_dup_ = 0;
    int out_[MAX_NODES];
    int n_out_ = 0;
    PlanStep step_[MAX_NODES];
    int n_steps_ = 0;
    bool full_ = false;
};

}  // namespace md::ai
