/* diff_coursehost: the host a course walk runs on. The seeded generator,
 * the clock the walk moves by hand, the event hook, and the settle every op
 * ends with.
 *
 * A course runs on the pool, so the host and the worker would print in
 * whatever order the scheduler picked. The runtime has one worker, and the
 * host calls nothing on an instance while that worker has work: after every
 * call that can start the course it settles, and only then reads or prints.
 * The settle drains the pool by a pooled fulfillment on an instance of its
 * own, which the one worker reaches only after everything queued before
 * it, and counts what the pool did meanwhile: every course entry, body,
 * wait, and event is noted, and the pool is at rest once two drains in a
 * row saw nothing noted. A wait on the course follows, since a wait ticks
 * and a tick may start the course again or put a resting lane back on the
 * pool, then another drain, and the settle goes round until the wait and
 * that drain saw nothing either. Until then the host never ticks, so a body
 * or a retry wait on the worker moves the clock with no other thread
 * reading it, and every deadline lapses on the worker.
 *
 * Only the host thread draws from the generator */
#include "diff_course.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum { WATCHDOG_SECS = 900 };

static const uint64_t k_seed_base = 0x9E3779B97F4A7C15ull;
static uint64_t g_state = 0x9E3779B97F4A7C15ull;
static atomic_llong g_now;
static atomic_ullong g_noted;
static _Atomic(GeasContract*) g_seen;
static _Atomic(GeasContract*) g_beside;
#define DRAIN_NAME "CourseDrain"

/* ---- the generator ---- */

void dc_seed(uint64_t seed) {
    g_state = k_seed_base ^ seed;
    if (g_state == 0) g_state = k_seed_base;
}

static uint64_t next_rand(void) {
    g_state ^= g_state >> 12;
    g_state ^= g_state << 25;
    g_state ^= g_state >> 27;
    return g_state * 0x2545F4914F6CDD1Dull;
}

uint32_t dc_below(uint32_t n) {
    return n ? (uint32_t)(next_rand() % n) : 0;
}

int dc_chance(uint32_t percent) {
    return dc_below(100) < percent;
}

/* ---- the clock ---- */

long long dc_now(void) {
    return atomic_load(&g_now);
}

void dc_clock_set(long long ms) {
    atomic_store(&g_now, ms);
}

void dc_clock_move(long long ms) {
    atomic_fetch_add(&g_now, ms);
}

static int64_t clock_now(void* user) {
    (void)user;
    return atomic_load(&g_now);
}

static void clock_sleep(void* user, uint64_t ms) {
    (void)user;
    dc_note();
    dc_clock_move((long long)ms);
    printf("  sleep %" PRIu64 " now %lld\n", ms, dc_now());
    dc_inside_fire(DC_AT_SLEEP, atomic_load(&g_seen));
}

/* ---- the hook ---- */

void dc_note(void) {
    atomic_fetch_add(&g_noted, 1);
}

void dc_beside(GeasContract* beside) {
    atomic_store(&g_beside, beside);
}

void dc_seen(GeasContract* c) {
    atomic_store(&g_seen, c);
}

void dc_forget(GeasContract* c) {
    GeasContract* seen = c;
    atomic_compare_exchange_strong(&g_seen, &seen, NULL);
    seen = c;
    atomic_compare_exchange_strong(&g_beside, &seen, NULL);
}

/* A course event carries where the course reads from inside its delivery */
static void print_course(const GeasEvent* e) {
    if (e->kind < GEAS_EVENT_COURSE_STARTED || e->kind > GEAS_EVENT_COURSE_CANCELLED) return;
    GeasCourseInfo info = { .size = sizeof(info) };
    GeasStatus st = geas_course_info(e->instance, &info);
    printf(" info %d state %u step %u status %u due %" PRId64, st, info.state, info.step,
           info.status, info.wait_due_ms);
    dc_print_lanes(e->instance);
}

static void on_event(void* user, const GeasEvent* e) {
    (void)user;
    if (e->contract && strcmp(e->contract, DRAIN_NAME) == 0) return;
    dc_note();
    /* A fresh handle's first events come before the host holds it, so
     * every instance but the one set beside prints as the walk's own */
    GeasContract* beside = atomic_load(&g_beside);
    int own = beside && e->instance == beside ? 2 : 1;
    printf("  ev %s kind %u item %s %u->%u at %" PRId64 " seq %" PRIu64 " own %d",
           e->contract ? e->contract : "-", e->kind, e->item ? e->item : "-", e->old_state,
           e->new_state, e->at_ms, e->seq, own);
    print_course(e);
    printf("\n");
}

/* ---- the drain ---- */

/* Answers a status every time, so the pledge never latches and the next
 * drain is taken like the first */
static GeasStatus drain_body(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)ctx;
    (void)args;
    (void)nargs;
    (void)out;
    return GEAS_ERR_TYPE;
}

static const GeasPledgeDesc k_drain_pledges[] = { { "d", NULL, 0, drain_body, -1 } };
static const GeasContractDesc k_drain_desc = {
    .name = DRAIN_NAME, .shape_hash = 0xD4A1, .version = 1,
    .npledges = 1, .pledges = k_drain_pledges,
};

/* One pooled fulfillment the worker reaches after everything queued
 * before it; answers 0 when the pool would not take it */
static int drain_once(CourseHost* h) {
    GeasFuture* f = geas_pledge_fulfill(h->drain, "d", NULL, 0, NULL, 0);
    if (!f) return 0;
    GeasValue out;
    memset(&out, 0, sizeof(out));
    GeasStatus st = geas_future_wait(f, &out);
    GeasStatus released = geas_future_release(f);
    return st == GEAS_ERR_TYPE && released == GEAS_OK;
}

/* Drains until two drains in a row saw the pool note nothing */
static void drain_quiet(CourseHost* h) {
    int quiet = 0;
    while (quiet < 2) {
        unsigned long long before = atomic_load(&g_noted);
        if (!drain_once(h)) {
            printf("drain FAILED\n");
            return;
        }
        quiet = atomic_load(&g_noted) == before ? quiet + 1 : 0;
    }
}

void dc_settle(CourseHost* h, GeasContract* c) {
    for (;;) {
        drain_quiet(h);
        if (!c) return;
        unsigned long long before = atomic_load(&g_noted);
        GeasCourseInfo info = { .size = sizeof(info) };
        GeasStatus st = geas_course_wait(c, -1, &info);
        if (st != GEAS_OK) printf("settle wait %d\n", st);
        /* The wait's tick may put a resting lane whose deadline fell due on
         * the pool while the course stays waiting, so the pool is drained
         * once more before the settle trusts the count */
        drain_quiet(h);
        if (atomic_load(&g_noted) == before) return;
    }
}

/* ---- the runtime ---- */

int dc_start(CourseHost* h) {
    memset(h, 0, sizeof(*h));
    if (atomic_load(&g_now) == 0) atomic_store(&g_now, 1000);
    /* A walk that never settles fails its gate instead of holding it */
    alarm(WATCHDOG_SECS);
    GeasRuntimeConfig cfg = { .max_threads = 1 };
    if (geas_runtime_init(&cfg, &h->rt) != GEAS_OK) return 0;
    setvbuf(stdout, NULL, _IOFBF, 1 << 16);
    printf("hook %d clock %d drain %d\n", geas_runtime_set_event_hook(h->rt, on_event, NULL),
           geas_runtime_set_clock(h->rt, clock_now, clock_sleep, NULL),
           geas_register_contract(h->rt, &k_drain_desc));
    return 1;
}

int dc_ready(CourseHost* h) {
    GeasStatus frozen = geas_runtime_freeze(h->rt);
    GeasStatus st = geas_contract_sign(h->rt, k_drain_desc.name, NULL, 0, 0, &h->drain);
    printf("freeze %d drain %d\n", frozen, st);
    return st == GEAS_OK;
}

void dc_stop(CourseHost* h) {
    dc_settle(h, NULL);
    dc_seen(NULL);
    dc_beside(NULL);
    geas_runtime_shutdown(h->rt);
    h->rt = NULL;
    h->drain = NULL;
}
