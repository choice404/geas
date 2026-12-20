// The probe surface the runtime gates read the engine through, the C++
// engine's half of tests/runtime/rt_probe.h: a latch, a flow flag, the event
// reservation, a table size, and the handful of engine functions a gate
// calls by name. Every entry is C callable and hidden, so a gate that links
// a flavour archive reaches it and the shared library exports none of it;
// the library's link leaves this unit out altogether. A probe takes no lock
// of its own, the gate holds the one its read needs
#include <geas/geas.h>

#include <cstddef>
#include <cstdint>

#include "buf.hpp"
#include "contract.hpp"
#include "core.hpp"
#include "course.hpp"
#include "events.hpp"
#include "future.hpp"
#include "park.hpp"
#include "runtime.hpp"
#include "status.hpp"

#define GEAS_PROBE extern "C" __attribute__((visibility("hidden")))

using namespace geas::rt;

// The gate's room for a resume record, RT_PROBE_RESUMED_WORDS of rt_probe.h
struct RtProbeResumed {
    uint64_t words[64];
};

namespace {

// The constants rt_probe.h spells for the gates are the engine's own
static_assert(tableFirstCap == 16);
static_assert(PledgePending == 0 && PledgeFulfilled == 1 && PledgeBroken == 2);
static_assert(CancelAsk == 1u && CancelBreak == 2u && CancelRelease == 4u && CancelGone == 8u);
static_assert(TxnNone == 0 && TxnOpen == 1 && TxnDone == 2 && TxnRolledBack == 3);
static_assert(GEAS_REMEDY_IDLE == 0 && GEAS_REMEDY_RUNNING == 1 && GEAS_REMEDY_DONE == 2 &&
              GEAS_REMEDY_FAILED == 3);
static_assert(sizeof(Resumed) <= sizeof(RtProbeResumed));
static_assert(alignof(Resumed) <= alignof(RtProbeResumed));

Resumed& resumedOf(RtProbeResumed* r) {
    return *reinterpret_cast<Resumed*>(r);
}

const Resumed& resumedOf(const RtProbeResumed* r) {
    return *reinterpret_cast<const Resumed*>(r);
}

}  // namespace

// ---- the locks ----

// The bare instance mutex, no count kept and no delivery at its release
GEAS_PROBE void rt_probe_mu_lock(GeasContract* c) {
    c->mu.lock();
}

GEAS_PROBE void rt_probe_mu_unlock(GeasContract* c) {
    c->mu.unlock();
}

GEAS_PROBE void rt_probe_lock(GeasContract* c) {
    lockInstance(c);
}

GEAS_PROBE void rt_probe_unlock(GeasContract* c) {
    unlockInstance(c);
}

GEAS_PROBE void rt_probe_runtime_lock(GeasRuntime* rt) {
    rt->lock.lock();
}

GEAS_PROBE void rt_probe_runtime_unlock(GeasRuntime* rt) {
    rt->lock.unlock();
}

// ---- the instance ----

GEAS_PROBE const GeasContractDesc* rt_probe_desc(const GeasContract* c) {
    return c->desc;
}

GEAS_PROBE GeasContractState rt_probe_state(const GeasContract* c) {
    return c->state;
}

GEAS_PROBE int rt_probe_has_heap(const GeasContract* c) {
    return c->heap.isEmpty() ? 0 : 1;
}

GEAS_PROBE uint8_t rt_probe_pledge_state(const GeasContract* c, size_t pledge) {
    return c->pledgeState[pledge];
}

GEAS_PROBE uint8_t rt_probe_sub_txn(const GeasContract* c, size_t sub) {
    return c->subTxn[sub];
}

GEAS_PROBE int rt_probe_is_autopark_dirty(const GeasContract* c) {
    return c->isAutoparkDirty;
}

GEAS_PROBE GeasFuture* rt_probe_futures(const GeasContract* c) {
    return c->futures;
}

GEAS_PROBE GeasFuture* rt_probe_future_next(const GeasFuture* future) {
    return future->next;
}

// ---- the flow ----

GEAS_PROBE int rt_probe_is_reclaimed(const GeasContract* c) {
    return c->isReclaimed;
}

GEAS_PROBE int rt_probe_is_released(const GeasContract* c) {
    return c->flow.isReleased;
}

GEAS_PROBE int rt_probe_is_term_lapsed(const GeasContract* c) {
    return c->flow.termLapsed;
}

GEAS_PROBE int rt_probe_is_remedy_active(const GeasContract* c) {
    return c->flow.isRemedyActive;
}

GEAS_PROBE uint32_t rt_probe_retrying(const GeasContract* c) {
    return c->flow.retrying;
}

GEAS_PROBE uint8_t rt_probe_remedy_state(const GeasContract* c, size_t remedy) {
    return c->flow.remedyState[remedy];
}

GEAS_PROBE uint32_t rt_probe_retry_attempts(const GeasContract* c, size_t pledge) {
    return c->flow.retryAttempts[pledge];
}

GEAS_PROBE int64_t rt_probe_retry_due_ms(const GeasContract* c, size_t pledge) {
    return c->flow.retryDueMs[pledge];
}

GEAS_PROBE void rt_probe_set_retry_attempts(GeasContract* c, size_t pledge, uint32_t attempts) {
    c->flow.retryAttempts[pledge] = attempts;
}

GEAS_PROBE void rt_probe_set_retry_due_ms(GeasContract* c, size_t pledge, int64_t due_ms) {
    c->flow.retryDueMs[pledge] = due_ms;
}

GEAS_PROBE uint64_t rt_probe_retry_delay(const GeasTermDesc* term, uint32_t attempt) {
    return retryDelay(*term, attempt);
}

// ---- the events and the cancel word ----

GEAS_PROBE int rt_probe_has_event_owner(const GeasContract* c) {
    return __atomic_load_n(&c->eventOwner, __ATOMIC_ACQUIRE) ? 1 : 0;
}

GEAS_PROBE int rt_probe_is_event_delivering(const GeasContract* c) {
    return c->isEventDelivering;
}

GEAS_PROBE uint32_t rt_probe_break_callers(const GeasContract* c) {
    return __atomic_load_n(&c->breakCallers, __ATOMIC_SEQ_CST);
}

// The new state read off the contract, as every emission in the engine does
GEAS_PROBE void rt_probe_event_queue(GeasContract* c, uint32_t kind, const char* item,
                                     uint32_t old_state) {
    eventQueue(c, kind, item, old_state, static_cast<uint32_t>(c->state));
}

GEAS_PROBE void rt_probe_publish_cancel(GeasContract* c, uint32_t bits) {
    publishCancel(c, bits);
}

// The cancel a break publishes before it takes the instance lock
GEAS_PROBE void rt_probe_request_cancel(GeasContract* c) {
    publishCancel(c, CancelBreak);
}

// ---- the course ----

GEAS_PROBE void rt_probe_set_course_wait_due_ms(GeasContract* c, int64_t due_ms) {
    if (!c->course) return;
    c->course->frame.wait_due_ms = due_ms;
}

// ---- the runtime tables ----

GEAS_PROBE size_t rt_probe_instance_count(const GeasRuntime* rt) {
    return rt->instances.size();
}

GEAS_PROBE size_t rt_probe_instance_cap(const GeasRuntime* rt) {
    return rt->instances.capacity();
}

GEAS_PROBE GeasStatus rt_probe_table_grow(void** base, size_t* cap, size_t need, size_t elem) {
    return toC(tableGrow(base, cap, need, elem));
}

// ---- the resume in its phases ----

GEAS_PROBE GeasStatus rt_probe_resume_read(GeasRuntime* rt, const char* dsn, const char* key,
                                           RtProbeResumed* r) {
    return toC(resumeRead(*rt, dsn, key, resumedOf(r)));
}

GEAS_PROBE GeasStatus rt_probe_resume_build(GeasRuntime* rt, uint64_t expected_hash,
                                            RtProbeResumed* r) {
    return toC(resumeBuild(*rt, expected_hash, resumedOf(r)));
}

// The key is the row's own, which the read copied beside its other columns
GEAS_PROBE GeasStatus rt_probe_claim_take(GeasRuntime* rt, const char* dsn, const char*,
                                          const RtProbeResumed* r, int* is_taken) {
    bool isTaken = false;
    Status st = claimTake(*rt, dsn, resumedOf(r), isTaken);
    *is_taken = isTaken ? 1 : 0;
    return toC(st);
}

GEAS_PROBE void rt_probe_resume_discard(RtProbeResumed* r) {
    resumeDiscard(resumedOf(r));
}
