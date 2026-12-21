/* rt_probe.h: the one door a gate takes to the runtime's insides. A gate
 * that reads a latch, a flow flag, the event reservation, or a table size,
 * or that calls one of the runtime's hidden functions, does it through the
 * rt_probe_* calls here and includes no runtime header of its own.
 *
 * Each probe is a function runtime-cxx/src/abi_probe.cpp defines with hidden
 * visibility, reachable from a gate that links a flavour's static archive
 * and absent from the shared library.
 *
 * A probe takes no lock of its own: a gate holds the lock the read needs,
 * rt_probe_mu_lock for the bare instance mutex or rt_probe_lock for the
 * runtime's own counted hold, whose outermost release delivers events. The
 * reads marked atomic are the ones the runtime publishes without a lock. */

#ifndef GEAS_RT_PROBE_H
#define GEAS_RT_PROBE_H

#include <geas/geas.h>
#include <geas/geas_store.h>
#include <geas/geas_wire.h>

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

/* The runtime constants a gate names */
#define GEAS_TABLE_FIRST_CAP 16

enum {
    PLEDGE_PENDING   = 0,
    PLEDGE_FULFILLED = 1,
    PLEDGE_BROKEN    = 2
};

enum {
    CANCEL_ASK     = 1u << 0,
    CANCEL_BREAK   = 1u << 1,
    CANCEL_RELEASE = 1u << 2,
    CANCEL_GONE    = 1u << 3
};

enum {
    TXN_NONE = 0,
    TXN_OPEN = 1,
    TXN_DONE = 2,
    TXN_ROLLED_BACK = 3
};

enum {
    REMEDY_IDLE    = 0,
    REMEDY_RUNNING = 1,
    REMEDY_DONE    = 2,
    REMEDY_FAILED  = 3
};

#ifdef GEAS_RUNTIME_TESTING
extern uint32_t geas_test_event_alloc_failures;
#endif

/* Room for the runtime's own resume record, which the runtime checks fits */
#define RT_PROBE_RESUMED_WORDS 64

typedef struct RtProbeResumed {
    uint64_t words[RT_PROBE_RESUMED_WORDS];
} RtProbeResumed;

/* ---- the locks ---- */

void rt_probe_mu_lock(GeasContract* c);
void rt_probe_mu_unlock(GeasContract* c);
void rt_probe_lock(GeasContract* c);
void rt_probe_unlock(GeasContract* c);
void rt_probe_runtime_lock(GeasRuntime* rt);
void rt_probe_runtime_unlock(GeasRuntime* rt);

/* ---- the instance ---- */

const GeasContractDesc* rt_probe_desc(const GeasContract* c);
GeasContractState rt_probe_state(const GeasContract* c);
int rt_probe_has_heap(const GeasContract* c);
uint8_t rt_probe_pledge_state(const GeasContract* c, size_t pledge);
uint8_t rt_probe_sub_txn(const GeasContract* c, size_t sub);
int rt_probe_is_autopark_dirty(const GeasContract* c);
GeasFuture* rt_probe_futures(const GeasContract* c);
GeasFuture* rt_probe_future_next(const GeasFuture* future);

/* ---- the flow ---- */

int rt_probe_is_reclaimed(const GeasContract* c);
int rt_probe_is_released(const GeasContract* c);
int rt_probe_is_term_lapsed(const GeasContract* c);
int rt_probe_is_remedy_active(const GeasContract* c);
uint32_t rt_probe_retrying(const GeasContract* c);
uint8_t rt_probe_remedy_state(const GeasContract* c, size_t remedy);
uint32_t rt_probe_retry_attempts(const GeasContract* c, size_t pledge);
int64_t rt_probe_retry_due_ms(const GeasContract* c, size_t pledge);
void rt_probe_set_retry_attempts(GeasContract* c, size_t pledge, uint32_t attempts);
void rt_probe_set_retry_due_ms(GeasContract* c, size_t pledge, int64_t due_ms);
uint64_t rt_probe_retry_delay(const GeasTermDesc* term, uint32_t attempt);

/* ---- the events and the cancel word ---- */

/* Atomic: whether a thread holds the instance's event queue */
int rt_probe_has_event_owner(const GeasContract* c);
int rt_probe_is_event_delivering(const GeasContract* c);
/* Atomic: the break calls inside geas_contract_break */
uint32_t rt_probe_break_callers(const GeasContract* c);
void rt_probe_event_queue(GeasContract* c, uint32_t kind, const char* item, uint32_t old_state);
void rt_probe_publish_cancel(GeasContract* c, uint32_t bits);
void rt_probe_request_cancel(GeasContract* c);

/* ---- the course ---- */

void rt_probe_set_course_wait_due_ms(GeasContract* c, int64_t due_ms);

/* ---- the runtime tables ---- */

size_t rt_probe_instance_count(const GeasRuntime* rt);
size_t rt_probe_instance_cap(const GeasRuntime* rt);
GeasStatus rt_probe_table_grow(void** base, size_t* cap, size_t need, size_t elem);

/* ---- the resume in its phases ---- */

GeasStatus rt_probe_resume_read(GeasRuntime* rt, const char* dsn, const char* key,
                                RtProbeResumed* r);
GeasStatus rt_probe_resume_build(GeasRuntime* rt, uint64_t expected_hash, RtProbeResumed* r);
GeasStatus rt_probe_claim_take(GeasRuntime* rt, const char* dsn, const char* key,
                               const RtProbeResumed* r, int* is_taken);
void rt_probe_resume_discard(RtProbeResumed* r);

#endif
