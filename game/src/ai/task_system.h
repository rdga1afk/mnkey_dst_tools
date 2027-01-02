#pragma once
// A planned task becomes the character's current one, is looked at every tick, and ends (AI slice 1, row A4; contract and addresses in the private docs).
// Behaviour fixed by vectors from the original's own functions (private tools_private/research/planner_body.py), the same cases as tools/tests/test_task_system.cpp.
// Order inside one frame in the original: the character's movement and body (Update, Sync), then the task tick (Tick), then the think (Think).
// Think is the driver for a character whose only work is its queue of orders; the original's other sources of work (AI packages, standing jobs) are not ported.
#include "planner.h"

#ifndef MD_PORTED_LOGIC
#error "ported game logic: list the including file in md_ported_logic() (tools/cmake/ported_logic.cmake)"
#endif

namespace md::ai {

// What the task system asks of and tells to the body's movement (movement.h).
struct Mover {
    void* ctx = nullptr;
    bool (*stopped)(void* ctx) = nullptr;
    void (*stop)(void* ctx) = nullptr;
    void (*prepare)(void* ctx) = nullptr;   // a move task starts: the old path is dropped and the speed mode reset
    bool (*arrived)(void* ctx) = nullptr;
    void (*go)(void* ctx, const float* point) = nullptr;
    void (*report_arrival)(void* ctx, const Target& target) = nullptr;
    bool (*walking)(void* ctx) = nullptr;
    bool (*at_point)(void* ctx, const float* point) = nullptr;
};

class TaskSystem {
public:
    static constexpr int MAX_PLAN = Planner::MAX_NODES;

    OrderQueue orders;

    // The planner on the front order; its plan goes to the plan queue and the first task is taken. Returns the plan's score, 0 = nothing was taken.
    float Plan(Planner& planner, const PlanWorld& world, const Mover& mover) {
        if (orders.Count() == 0) return 0.f;
        orders.TakeReplan();
        replan_ = false;
        float score = planner.Plan(world, orders.At(0));
        n_plan_ = 0;
        for (int i = 0; score > 0.f && i < planner.Steps(); ++i) plan_[n_plan_++] = planner.Step(i);
        if (score > 0.f && !Accept(world, mover)) score = 0.f;
        if (!(score > 0.f)) n_plan_ = 0;
        return score;
    }

    // Once a frame. A task whose result is true ends, but only after its first update has run.
    void Tick(const PlanWorld& world, const Mover& mover) {
        accepts_ = 0;
        if (!has_task_ || !has_slot_) replan_ = true;
        if (!has_task_) { ++accepts_; return; }   // without a task the original tries its (here empty) standing list, and that try counts among the five
        if (updated_ && ResultTrue(world, task_.type)) End(world, mover);
    }

    // Once a frame, after Tick. A new order (or a finished one) ends the running task and starts the front order again, even when it is the same work;
    // without that the running task is only checked, and the planner is asked again only if the order it came from is no longer the front one.
    void Think(Planner& planner, const PlanWorld& world, const Mover& mover) {
        accepts_ = 0;
        if (orders.TakeReplan()) { replan_ = true; has_slot_ = false; }
        if (replan_) {
            EndTask(mover);
            has_slot_ = false;
        } else if (has_task_) {
            CheckTask(world, mover);
        }
        Drive(planner, world, mover);
        if (!has_task_) has_slot_ = false;
    }

    // The move task's own step, once a frame: ask the movement to go to the task's point, then notice that it arrived or stopped. Acted on at the next Sync.
    void Update(const Mover& mover) {
        if (!has_task_) return;
        if (task_.point[0] == 0.f && task_.point[1] == 0.f && task_.point[2] == 0.f) arrived_flag_ = true;   // no point: nowhere to go
        else mover.go(mover.ctx, task_.point);
        updated_ = true;
        if (mover.stopped(mover.ctx)) {
            stopped_flag_ = true;
        } else if (mover.arrived(mover.ctx)) {
            if (mover.report_arrival) mover.report_arrival(mover.ctx, task_.target);
            arrived_flag_ = true;
        }
    }

    // The movement's next turn: what Update noticed is acted on. «Arrived» drops the order and asks for a new plan; «stopped» ends the task too.
    void Sync(const PlanWorld& world, const Mover& mover) {
        const bool arrived = arrived_flag_;
        const bool stopped = stopped_flag_;
        if (arrived) {
            arrived_flag_ = false;
            DropDoneOrder();
            replan_ = true;
            has_slot_ = false;
        }
        arrived_flag_ = false;
        stopped_flag_ = false;
        if (stopped) End(world, mover);
    }

    void Updated() { updated_ = true; }   // for tests: the task's first update has run

    // The current task is over: its order leaves the queue, then the next planned task is taken or a new plan is asked for.
    void End(const PlanWorld& world, const Mover& mover) {
        DropDoneOrder();
        EndTask(mover);
        replan_ = true;
        has_slot_ = false;
        (void)world;
    }

    bool HasTask() const { return has_task_; }
    const PlanStep& Task() const { return task_; }
    int TaskSerial() const { return serial_; }     // counts the tasks started, so that «the same task goes on» can be seen
    int Planned() const { return n_plan_; }
    const PlanStep& PlanAt(int i) const { return plan_[i]; }
    bool WantsPlan() const { return replan_; }
    bool Blocked() const { return blocked_; }      // a planned preparation step was not done yet when its turn came

private:
    static const OrderType* TypeOf(int id) {
        for (const OrderType& t : kOrderTypes) {
            if (t.id == id) return &t;
        }
        return nullptr;
    }

    static bool ResultTrue(const PlanWorld& world, int type) {
        const OrderType* t = TypeOf(type);
        for (int i = 0; t && i < t->n_effects; ++i) {
            if (!world.met(world.ctx, t->effects[i].key, t->effects[i].wanted)) return false;
        }
        return t != nullptr;
    }

    static bool ConditionsTrue(const PlanWorld& world, const PlanStep& s) {
        const OrderType* t = TypeOf(s.type);
        for (int i = 0; t && i < t->n_conds; ++i) {
            if (!world.met(world.ctx, t->conds[i].key, t->conds[i].wanted)) return false;
        }
        if (t && t->extra.key != 0) return s.target.kind != 0xb && world.met(world.ctx, t->extra.key, t->extra.wanted);
        return t != nullptr;
    }

    // The same work: same type and target, and for a type that takes its point and has no target, the same point.
    static bool Equivalent(int type, const Target& target, const float* point, const PlanStep& task) {
        if (type != task.type || !(target == task.target)) return false;
        const OrderType* t = TypeOf(type);
        if (t && t->needs_target && target.kind == 0xb) return point[0] == task.point[0] && point[1] == task.point[1] && point[2] == task.point[2];
        return true;
    }

    // The running task, once a frame while nothing asks for a new plan.
    void CheckTask(const PlanWorld& world, const Mover& mover) {
        if (updated_ && ResultTrue(world, task_.type)) { End(world, mover); return; }
        if (mover.arrived(mover.ctx) && !mover.walking(mover.ctx) && !mover.at_point(mover.ctx, task_.point)) {   // the movement came to an end somewhere else
            if (mover.report_arrival) mover.report_arrival(mover.ctx, task_.target);
            arrived_flag_ = true;
            return;
        }
        if (!ConditionsTrue(world, task_)) End(world, mover);
    }

    // The front order: dropped if done or worth nothing; kept if the running task already serves it; else planned. With nothing to do the movement is told to stop.
    void Drive(Planner& planner, const PlanWorld& world, const Mover& mover) {
        if (orders.Count() > 0) {
            const Order& front = orders.At(0);
            const bool served = has_task_ && Equivalent(front.type, front.target, front.point, task_);
            // (done-and-served is here as in the original; the checks above end such a task first, so no vector reaches it)
            if ((served && updated_ && ResultTrue(world, task_.type)) || !(world.score(world.ctx, front.type) > 0.f)) orders.PopFront();
        }
        if (orders.Count() > 0) {
            const Order& front = orders.At(0);
            if (has_slot_ && has_task_ && front.type == slot_type_ && front.target == slot_target_) return;
            const int type = front.type;
            const Target target = front.target;
            if (Plan(planner, world, mover) > 0.f) {
                has_slot_ = true; slot_type_ = type; slot_target_ = target;
                return;
            }
        }
        mover.stop(mover.ctx);
    }

    void DropDoneOrder() {
        if (has_task_ && orders.Count() > 0 && Equivalent(orders.At(0).type, orders.At(0).target, orders.At(0).point, task_)) orders.PopFront();
    }

    bool Accept(const PlanWorld& world, const Mover& mover) {
        if (++accepts_ > 5) return false;   // at most five a tick
        while (n_plan_ > 0) {
            const PlanStep step = plan_[0];
            for (int i = 1; i < n_plan_; ++i) plan_[i - 1] = plan_[i];
            --n_plan_;
            const OrderType* t = TypeOf(step.type);
            if (t && t->goal) { SetTask(world, mover, step); return true; }
            if (!t || (t->n_effects == 0 && t->extra.key == 0) || !ResultTrue(world, step.type)) { blocked_ = true; return false; }   // a preparation step already done is skipped (no vector)
        }
        return false;
    }

    void SetTask(const PlanWorld& world, const Mover& mover, const PlanStep& step) {
        if (has_task_ && Equivalent(step.type, step.target, step.point, task_)) return;   // the running task goes on
        if (has_task_) EndTask(mover);
        if (!ConditionsTrue(world, step)) { mover.stop(mover.ctx); return; }
        task_ = step; has_task_ = true; updated_ = false; ++serial_;
        mover.prepare(mover.ctx);
    }

    void EndTask(const Mover& mover) {
        if (!has_task_) return;
        if (mover.stopped(mover.ctx)) mover.stop(mover.ctx);   // so in the original: the stop is told to a movement that says it has stopped
        has_task_ = false;
    }

    PlanStep plan_[MAX_PLAN];
    int n_plan_ = 0;
    PlanStep task_;
    bool has_task_ = false;
    bool updated_ = false;
    bool replan_ = false;
    bool has_slot_ = false;   // the order the running task came from
    int slot_type_ = 0;
    Target slot_target_;
    bool arrived_flag_ = false;
    bool stopped_flag_ = false;
    bool blocked_ = false;
    int accepts_ = 0;
    int serial_ = 0;
};

}  // namespace md::ai
