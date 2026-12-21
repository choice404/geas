/* stress_course: host threads racing signals, ticks, course reads and
 * waits, cancel requests, parks, claims, releases, and breaks over a few
 * instances whose course is running, on the real clock, with the ticker
 * running, round after round, against the runtime. The course calls a
 * pledge that retries, runs a together of three calls, one of them inside a
 * transactional subcontract, forks three lanes whose bodies run at once
 * and two of which wait (stress_lanes.c), selects over a signal and a timeout, sleeps,
 * awaits the signal with a within, and calls once more, so entries, waits,
 * joined calls, lapses, and remedy passes land while other threads call in.
 * A claimer that wins a row signals and waits on the course it got, then
 * parks it back and lets it go or keeps it. It compares nothing; it holds
 * the rules a host leans on, built under TSan and under ASan so a race or a
 * leak fails it:
 *
 *   - each instance's events arrive with a gapless seq, one after another
 *   - an instance ends once, RECLAIMED or RELEASED, and nothing follows but
 *     the one end of a course entry that was running when it ended
 *   - Broken is final
 *   - COURSE_STARTED comes at most once and before every other course
 *     event; every entry, STARTED or RESUMED, is followed by exactly one
 *     landing, SUSPENDED or an end, before the next entry; a course ends at
 *     most once, FINISHED, HALTED, or CANCELLED, and no course event
 *     follows its end
 *   - a hook reads the course and its lanes and its wait on the course is
 *     refused
 *   - a lane enters at 0 or a step of its own, every read of a lane holds
 *     to the lane states, its own steps, and a status only when stopped, a
 *     lane waits only at a wait of its own, no lane is inside its function
 *     once the pool drained, an instance never claimed has every lane it
 *     launched ended, and the closing break leaves no lane waiting
 *   - a park answers OK or the refusal of a running course, a claim OK,
 *     GEAS_ERR_NAME, or GEAS_ERR_STATE, a course read and a wait GEAS_OK
 *   - an ended instance frees once its course settled, its course entries,
 *     together calls, and lanes still on the pool or not
 *
 * Every handle is kept to the round's end, where each one is ended and its
 * course waited out. Even rounds then drain the queue by a barrier body that
 * holds every worker at once, one instance for each worker, and hold the
 * lanes to their settled rules before any instance is freed; odd rounds free
 * every instance at once, the pool still busy with nodes of it, each node
 * holding its instance's memory until it ran, and a free that meets a body
 * or a lane function still running is tried again until that work is done
 *
 *   stress_course STORE [rounds] */
#include "stress_lanes.h"

#include <geas/geas.h>

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { NINST = 4, NTHREADS = 8, NOPS = 120, NWORKERS = 4, NKEPT = 48, MAX_TRACKS = 1024,
       NSLOTS = 12 };

typedef struct Track {
    GeasContract* c;
    uint64_t last_seq;
    int released;
    int reclaimed;
    int is_broken;
    int course_events;
    int is_entered;
    int is_course_over;
} Track;

/* The claimed instances one thread keeps to the end of the round */
typedef struct Kept {
    GeasContract* c[NKEPT];
    int n;
} Kept;

static GeasRuntime* g_rt;
static const char* g_dsn;
static GeasContract* g_inst[NINST];
static char g_keys[NINST][32];
static Track g_track[MAX_TRACKS];
static pthread_mutex_t g_track_mu = PTHREAD_MUTEX_INITIALIZER;
static Kept g_kept[NTHREADS];
static atomic_int g_failures;
static atomic_int g_next_arg;
static atomic_int g_claims;
static atomic_int g_parks;
static atomic_int g_finished;
static atomic_int g_cancelled;
static atomic_int g_entries;
static atomic_int g_free_now;
static atomic_int g_free_later;

#define CHECK(cond, what) SL_CHECK(cond, what)

void sl_fail(const char* what, const char* file, int line) {
    atomic_fetch_add(&g_failures, 1);
    fprintf(stderr, "[stress_course] FAIL: %s (%s:%d)\n", what, file, line);
}

static GeasValue int_val(int64_t i) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_INT;
    v.as.i = i;
    return v;
}

static void nap(long ns) {
    struct timespec delay = { 0, ns };
    nanosleep(&delay, NULL);
}

/* ---- the contract ---- */

/* Ok most of the time, an Err of variant 0 on a multiple of seven, and a
 * status failure the retry runs again on a multiple of five */
static GeasStatus body(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    int64_t n = nargs > 0 ? args[0].as.i : 0;
    nap(200000);
    if (n % 5 == 0) return GEAS_ERR_TYPE;
    GeasValue* box = geas_box(ctx);
    if (!box) return GEAS_ERR_OOM;
    memset(box, 0, sizeof(*box));
    if (n % 7 == 0) box->ty = GEAS_TY_SUM;
    else *box = int_val(n);
    memset(out, 0, sizeof(*out));
    out->ty = GEAS_TY_RESULT;
    out->tag = n % 7 == 0 ? 1 : 0;
    out->as.box = box;
    return GEAS_OK;
}

static GeasStatus remedy(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)ctx;
    int64_t n = nargs > 0 ? args[0].as.i : 1;
    if (n % 3 == 1) return GEAS_ERR_TYPE;
    memset(out, 0, sizeof(*out));
    out->ty = GEAS_TY_RESULT;
    return GEAS_OK;
}

static uint32_t stop(GeasCourseFrame* f, GeasStatus st) {
    f->status = st;
    return GEAS_COURSE_STOPPED;
}

/* The course, laid out the way a compiled one is: the step stored and the
 * checkpoint called before every operation, every value kept in a slot */
static uint32_t course(void* ctx, GeasCourseFrame* f) {
    uint32_t ready = GEAS_COURSE_WAIT;
    uint32_t chosen = 0;
    GeasStatus st;
    atomic_fetch_add(&g_entries, 1);
    switch (f->step) {
    case 0: break;
    case 1: goto step_1;
    case 2: goto step_2;
    case 6: goto step_6;
    case 7: goto step_7;
    case 8: goto step_8;
    case 9: goto step_9;
    default: return stop(f, GEAS_ERR_STATE);
    }
    {
        GeasValue args[1] = { int_val(1 + atomic_fetch_add(&g_next_arg, 1) % 23) };
        GeasValue out = { 0 };
        st = geas_course_call(ctx, f, P0, args, 1, &out);
        if (st != GEAS_OK) return stop(f, st);
        f->slots[0] = out;
    }
    f->step = 1;
    st = geas_course_checkpoint(ctx, f);
    if (st != GEAS_OK) return stop(f, st);
step_1:
    {
        GeasValue args[3] = { int_val(2), int_val(1 + atomic_fetch_add(&g_next_arg, 1) % 29), int_val(4) };
        GeasCourseCall calls[3] = { { P1, &args[0], 1 }, { P2, &args[1], 1 }, { P5, &args[2], 1 } };
        GeasValue outs[3] = { { 0 }, { 0 }, { 0 } };
        st = geas_course_together(ctx, f, calls, 3, &ready, outs);
        if (st != GEAS_OK) return stop(f, st);
        if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
        f->slots[1] = outs[0];
        f->slots[2] = outs[1];
        f->slots[3] = outs[2];
    }
    f->step = SL_FORK_STEP;
    st = geas_course_checkpoint(ctx, f);
    if (st != GEAS_OK) return stop(f, st);
step_2:
    {
        uint32_t end = sl_fork(ctx, f);
        if (end != 0) return end;
    }
    f->step = 6;
    st = geas_course_checkpoint(ctx, f);
    if (st != GEAS_OK) return stop(f, st);
step_6:
    {
        GeasCourseArm arms[2] = { { 0, SIG, 0 }, { 1, 0, 25 } };
        GeasValue payload = { 0 };
        st = geas_course_select(ctx, f, arms, 2, &ready, &chosen, &payload);
        if (st != GEAS_OK) return stop(f, st);
        if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
        f->slots[4] = int_val(chosen);
    }
    f->step = 7;
    st = geas_course_checkpoint(ctx, f);
    if (st != GEAS_OK) return stop(f, st);
step_7:
    st = geas_course_sleep(ctx, f, 4, &ready);
    if (st != GEAS_OK) return stop(f, st);
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    f->step = 8;
    st = geas_course_checkpoint(ctx, f);
    if (st != GEAS_OK) return stop(f, st);
step_8:
    {
        GeasValue out = { 0 };
        st = geas_course_await(ctx, f, SIG, 1, 15, &ready, &out);
        if (st != GEAS_OK) return stop(f, st);
        if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
        f->slots[5] = out;
    }
    f->step = 9;
    st = geas_course_checkpoint(ctx, f);
    if (st != GEAS_OK) return stop(f, st);
step_9:
    {
        GeasValue args[1] = { int_val(6) };
        GeasValue out = { 0 };
        st = geas_course_call(ctx, f, P4, args, 1, &out);
        if (st != GEAS_OK) return stop(f, st);
        f->slots[6] = out;
    }
    return GEAS_COURSE_DONE;
}

static const uint32_t k_retry_on[] = { 0 };
static const GeasPledgeDesc k_pledges[NITEMS] = {
    { "p0", NULL, 1, body, -1 }, { "p1", NULL, 1, body, -1 }, { "p2", NULL, 1, body, -1 },
    { "sig", NULL, 1, NULL, -1 }, { "p4", NULL, 1, body, -1 }, { "p5", NULL, 1, body, 0 },
    { "p6", NULL, 1, body, -1 }, { "p7", NULL, 1, body, 0 }, { "p8", NULL, 1, body, -1 },
};
static const uint8_t k_kinds[NITEMS] = { GEAS_KIND_PLEDGE, GEAS_KIND_PLEDGE, GEAS_KIND_PLEDGE,
                                         GEAS_KIND_SIGNAL, GEAS_KIND_PLEDGE, GEAS_KIND_PLEDGE,
                                         GEAS_KIND_PLEDGE, GEAS_KIND_PLEDGE, GEAS_KIND_PLEDGE };
static const GeasTermDesc k_terms[NITEMS] = {
    { .retry_count = 2, .retry_every_ms = 1, .retry_backoff = 2.0, .nretry_on = 1,
      .retry_on = k_retry_on },
    { .within_ms = 400 },
    { .retry_count = 1, .retry_every_ms = 2 },
    { .within_ms = 300 },
    { 0 },
    { 0 },
    { .within_ms = 250, .retry_count = 2, .retry_every_ms = 1, .nretry_on = 1, .retry_on = k_retry_on },
    { 0 },
    { 0 },
};
static const GeasRemedyDesc k_remedies[] = {
    { "undo0", NULL, P0, 1, remedy, { .retry_count = 1, .retry_every_ms = 1 } },
    { "undo2", NULL, P2, 0, remedy, { .within_ms = 50 } },
};
static const char* const k_subs[] = { "Held" };
static const uint8_t k_sub_flags[] = { GEAS_SUB_TRANSACTIONAL };
static const GeasContractDesc k_desc = {
    .name = "CourseStress", .shape_hash = 0x5170, .version = 1,
    .npledges = NITEMS, .pledges = k_pledges, .nsubs = 1, .subs = k_subs,
    .sub_flags = k_sub_flags, .pledge_kinds = k_kinds, .pledge_terms = k_terms,
    .nremedies = 2, .remedies = k_remedies,
    .course_fn = course, .course_nslots = NSLOTS, .course_hash = 0x5171,
};

/* ---- the tracks ---- */

/* The track of a handle, made on first sight. Under g_track_mu */
static Track* track_of(GeasContract* c) {
    Track* spare = NULL;
    for (int i = 0; i < MAX_TRACKS; i++) {
        if (g_track[i].c == c) return &g_track[i];
        if (!g_track[i].c && !spare) spare = &g_track[i];
    }
    CHECK(spare, "a track for every live instance");
    if (!spare) return NULL;
    memset(spare, 0, sizeof(*spare));
    spare->c = c;
    return spare;
}

/* One course event held to the order a course keeps. Under g_track_mu */
static void track_course(Track* t, uint32_t kind) {
    CHECK(!t->is_course_over, "no course event after the course ended");
    int is_entry = kind == GEAS_EVENT_COURSE_STARTED || kind == GEAS_EVENT_COURSE_RESUMED;
    if (kind == GEAS_EVENT_COURSE_STARTED) CHECK(t->course_events == 0, "COURSE_STARTED comes first and once");
    if (is_entry) CHECK(!t->is_entered, "an entry lands before the next entry");
    if (kind == GEAS_EVENT_COURSE_SUSPENDED) CHECK(t->is_entered, "SUSPENDED follows an entry");
    t->course_events++;
    t->is_entered = is_entry;
    if (is_entry || kind == GEAS_EVENT_COURSE_SUSPENDED) return;
    t->is_course_over = 1;
    if (kind == GEAS_EVENT_COURSE_FINISHED) atomic_fetch_add(&g_finished, 1);
    if (kind == GEAS_EVENT_COURSE_CANCELLED) atomic_fetch_add(&g_cancelled, 1);
}

static int is_course_end(uint32_t kind) {
    return kind >= GEAS_EVENT_COURSE_FINISHED && kind <= GEAS_EVENT_COURSE_CANCELLED;
}

static void track_event(Track* t, const GeasEvent* e) {
    if (t->released || t->reclaimed) {
        CHECK(is_course_end(e->kind) && t->is_entered, "only a running entry's end follows RECLAIMED or RELEASED");
    }
    CHECK(t->last_seq == 0 || e->seq == t->last_seq + 1, "gapless seq");
    t->last_seq = e->seq;
    if (e->kind == GEAS_EVENT_RECLAIMED) t->reclaimed++;
    if (e->kind == GEAS_EVENT_RELEASED) t->released++;
    if (e->kind >= GEAS_EVENT_COURSE_STARTED && e->kind <= GEAS_EVENT_COURSE_CANCELLED) track_course(t, e->kind);
    if (e->kind != GEAS_EVENT_STATE_CHANGED) return;
    CHECK(!t->is_broken, "Broken is final");
    t->is_broken = e->new_state == GEAS_BROKEN;
}

static int is_drain_event(const GeasEvent* e) {
    return e->contract && strcmp(e->contract, "CourseStress") != 0;
}

static void on_event(void* user, const GeasEvent* e) {
    (void)user;
    if (is_drain_event(e)) return;
    pthread_mutex_lock(&g_track_mu);
    Track* t = track_of(e->instance);
    if (t) track_event(t, e);
    pthread_mutex_unlock(&g_track_mu);
    GeasCourseInfo info = { .size = sizeof(info) };
    CHECK(geas_course_info(e->instance, &info) == GEAS_OK, "a hook reads the course");
    sl_read_lanes(e->instance);
    CHECK(geas_course_wait(e->instance, 5, &info) == GEAS_ERR_STATE, "a hook's wait on the course is refused");
    CHECK(geas_contract_break(e->instance) == GEAS_ERR_STATE, "a hook's break is refused");
}

/* ---- the ops ---- */

static uint64_t step(uint64_t* s) {
    *s ^= *s << 13;
    *s ^= *s >> 7;
    *s ^= *s << 17;
    return *s;
}

static void read_course(GeasContract* c, int64_t timeout_ms) {
    GeasCourseInfo info = { .size = sizeof(info) };
    CHECK(geas_course_info(c, &info) == GEAS_OK, "a course read answers OK");
    CHECK(info.state >= GEAS_COURSE_RUNNING && info.state <= GEAS_COURSE_CANCELLED, "a course state");
    CHECK(info.step <= SL_LAST_STEP, "a step of the course");
    sl_read_lanes(c);
    if (timeout_ms < 0) return;
    CHECK(geas_course_wait(c, timeout_ms, &info) == GEAS_OK, "a course wait answers OK");
}

static void park_one(GeasContract* c, const char* key) {
    GeasStatus st = geas_instance_park(c, g_dsn, key);
    CHECK(st == GEAS_OK || st == GEAS_ERR_STATE, "a park answers OK or STATE");
    if (st == GEAS_OK) atomic_fetch_add(&g_parks, 1);
}

static void end_one(GeasContract* c, int is_release) {
    GeasStatus st = is_release ? geas_contract_release(c) : geas_contract_break(c);
    CHECK(st == GEAS_OK || st == GEAS_ERR_STATE, "a break and a release answer OK or STATE");
    if (st != GEAS_OK) return;
    CHECK(geas_contract_break(c) == GEAS_ERR_STATE || !is_release, "break after release");
    CHECK(geas_contract_release(c) == GEAS_ERR_STATE, "release after an end");
    CHECK(geas_instance_park(c, g_dsn, "ended") == GEAS_ERR_STATE || !is_release, "park after release");
}

/* A claim of one key. The winner signals the course it got and waits on
 * it, then parks it back and lets it go, or keeps it live to the round's
 * end; either way the handle stays in kept */
static void claim_one(int slot, uint64_t* rng, Kept* kept) {
    if (kept->n >= NKEPT) return;
    GeasContract* c = NULL;
    GeasStatus st = geas_instance_claim(g_rt, g_dsn, g_keys[slot], 0, &c);
    CHECK(st == GEAS_OK || st == GEAS_ERR_NAME || st == GEAS_ERR_STATE, "a claim answers OK, NAME, or STATE");
    CHECK((st == GEAS_OK) == (c != NULL), "a claim hands back an instance exactly when it wins");
    if (!c) return;
    atomic_fetch_add(&g_claims, 1);
    kept->c[kept->n++] = c;
    GeasValue arg = int_val(3);
    (void)geas_signal(c, "sig", &arg, 1);
    read_course(c, (int64_t)(step(rng) % 4));
    if (step(rng) % 2) return;
    park_one(c, g_keys[slot]);
    end_one(c, 1);
}

static void one_op(uint64_t* rng, Kept* kept) {
    int slot = (int)(step(rng) % NINST);
    GeasContract* c = g_inst[slot];
    GeasValue arg = int_val((int64_t)(step(rng) % 9));
    switch (step(rng) % 14) {
    case 0: case 1: (void)geas_signal(c, "sig", &arg, 1); return;
    case 2: (void)geas_instance_tick(c); return;
    case 3: (void)geas_runtime_tick(g_rt); return;
    case 4: read_course(c, -1); return;
    case 5: read_course(c, (int64_t)(step(rng) % 3)); return;
    case 6: case 7: park_one(c, g_keys[slot]); return;
    case 8: case 9: claim_one(slot, rng, kept); return;
    case 10: (void)geas_contract_state(c); (void)geas_partial_count(c, GEAS_ITEM_BROKEN); return;
    case 11: if (step(rng) % 24 == 0) (void)geas_contract_request_cancel(c); return;
    case 12: if (step(rng) % 16 == 0) end_one(c, 1); return;
    default: if (step(rng) % 20 == 0) end_one(c, 0);
    }
}

static void* worker(void* arg) {
    uintptr_t id = (uintptr_t)arg;
    uint64_t rng = 0x9E3779B97F4A7C15ull ^ (id * 0x100000001B3ull);
    Kept* kept = &g_kept[id % NTHREADS];
    for (int i = 0; i < NOPS; i++) {
        one_op(&rng, kept);
        if (i % 4 == 0) nap(400000);
    }
    return NULL;
}

/* ---- the drain ---- */

/* Holds each worker until every worker is inside it, ten seconds at most */
static atomic_int g_drain_in;
static GeasStatus drain_body(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)ctx;
    (void)args;
    (void)nargs;
    atomic_fetch_add(&g_drain_in, 1);
    for (int i = 0; i < 10000 && atomic_load(&g_drain_in) < NWORKERS; i++) nap(1000000);
    CHECK(atomic_load(&g_drain_in) >= NWORKERS, "every worker reaches the drain");
    memset(out, 0, sizeof(*out));
    out->ty = GEAS_TY_RESULT;
    return GEAS_OK;
}

static const GeasPledgeDesc k_drain_pledges[] = { { "d", NULL, 0, drain_body, -1 } };
static const GeasContractDesc k_drain_desc = {
    .name = "CourseStressDrain", .shape_hash = 0x5172, .version = 1,
    .npledges = 1, .pledges = k_drain_pledges,
};

/* Every task queued before this call has finished once it returns */
static void drain_queue(void) {
    GeasContract* c[NWORKERS] = { 0 };
    GeasFuture* f[NWORKERS] = { 0 };
    atomic_store(&g_drain_in, 0);
    for (int i = 0; i < NWORKERS; i++) {
        CHECK(geas_contract_sign(g_rt, k_drain_desc.name, NULL, 0, 0, &c[i]) == GEAS_OK, "sign the drain");
        if (c[i]) f[i] = geas_pledge_fulfill(c[i], "d", NULL, 0, NULL, 0);
    }
    for (int i = 0; i < NWORKERS; i++) {
        GeasValue out;
        CHECK(f[i] && geas_future_wait(f[i], &out) == GEAS_OK, "the drain runs");
        CHECK(f[i] && geas_future_release(f[i]) == GEAS_OK, "the drain releases");
        if (!c[i]) continue;
        CHECK(geas_contract_break(c[i]) == GEAS_OK, "the drain breaks");
        CHECK(geas_contract_free(c[i]) == GEAS_OK, "the drain frees");
    }
}

/* ---- a round ---- */

/* Ends a handle that is still live and waits its course out */
static void settle_one(GeasContract* c) {
    GeasStatus st = geas_contract_break(c);
    CHECK(st == GEAS_OK || st == GEAS_ERR_STATE, "the closing break");
    GeasCourseInfo info = { .size = sizeof(info) };
    CHECK(geas_course_wait(c, -1, &info) == GEAS_OK, "the course settles");
    CHECK(info.state != GEAS_COURSE_RUNNING && info.state != GEAS_COURSE_WAITING, "an ended instance's course is over");
}

/* A free that meets a body, a pass, or a lane function still running
 * answers GEAS_ERR_STATE and is tried again, ten seconds at most; queued
 * nodes never hold it back */
static GeasStatus free_soon(GeasContract* c) {
    GeasStatus st = geas_contract_free(c);
    atomic_fetch_add(st == GEAS_OK ? &g_free_now : &g_free_later, 1);
    for (int i = 0; i < 10000 && st == GEAS_ERR_STATE; i++) {
        nap(1000000);
        st = geas_contract_free(c);
    }
    return st;
}

/* Holds a finished instance to its one ending and its course to its order,
 * then forgets and frees it, at once when the round did not drain */
static void retire(GeasContract* c, int is_drained) {
    pthread_mutex_lock(&g_track_mu);
    Track* t = track_of(c);
    if (t) {
        CHECK(t->released + t->reclaimed == 1, "an instance ends exactly once");
        CHECK(!t->is_entered, "every entry of the course landed");
        t->c = NULL;
    }
    pthread_mutex_unlock(&g_track_mu);
    GeasStatus st = is_drained ? geas_contract_free(c) : free_soon(c);
    CHECK(st == GEAS_OK, "an ended instance frees");
}

/* A drained round holds the lanes to their settled rules first; an
 * undrained one reads them as they stand and frees at once */
static void close_one(GeasContract* c, int is_claimed, int is_drained) {
    if (is_drained) sl_check_settled(c, is_claimed);
    else sl_read_lanes(c);
    retire(c, is_drained);
}

static void close_round(int round) {
    int is_drained = round % 2 == 0;
    for (int i = 0; i < NINST; i++) settle_one(g_inst[i]);
    for (int t = 0; t < NTHREADS; t++) {
        for (int i = 0; i < g_kept[t].n; i++) settle_one(g_kept[t].c[i]);
    }
    if (is_drained) drain_queue();
    for (int i = 0; i < NINST; i++) close_one(g_inst[i], 0, is_drained);
    for (int t = 0; t < NTHREADS; t++) {
        for (int i = 0; i < g_kept[t].n; i++) close_one(g_kept[t].c[i], 1, is_drained);
        g_kept[t].n = 0;
    }
}

static void round_once(int round) {
    pthread_t th[NTHREADS];
    for (int i = 0; i < NINST; i++) {
        snprintf(g_keys[i], sizeof(g_keys[i]), "r%d-k%d", round, i);
        CHECK(geas_contract_sign(g_rt, k_desc.name, NULL, 0, 0, &g_inst[i]) == GEAS_OK, "sign");
    }
    for (uintptr_t t = 0; t < NTHREADS; t++) {
        pthread_create(&th[t], NULL, worker, (void*)(t + (uintptr_t)round * NTHREADS));
    }
    for (int t = 0; t < NTHREADS; t++) pthread_join(th[t], NULL);
    close_round(round);
}

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: stress_course STORE [rounds]\n");
        return 2;
    }
    g_dsn = argv[1];
    int rounds = argc > 2 ? atoi(argv[2]) : 6;
    GeasRuntimeConfig cfg = { .max_threads = NWORKERS };
    if (geas_runtime_init(&cfg, &g_rt) != GEAS_OK) return 2;
    CHECK(geas_register_contract(g_rt, &k_desc) == GEAS_OK, "register");
    CHECK(geas_register_contract(g_rt, &k_drain_desc) == GEAS_OK, "register the drain");
    CHECK(geas_runtime_set_event_hook(g_rt, on_event, NULL) == GEAS_OK, "hook");
    CHECK(geas_runtime_start_ticker(g_rt, 1) == GEAS_OK, "the ticker starts");
    for (int r = 0; r < rounds; r++) round_once(r);
    geas_runtime_shutdown(g_rt);
    int failures = atomic_load(&g_failures);
    if (failures) {
        fprintf(stderr, "[stress_course] %d failure(s)\n", failures);
        return 1;
    }
    printf("[stress_course] ok: %d rounds, %d course entries, %d finished, %d cancelled, %d parks, %d claims won,"
           " %d frees at once and %d after running work\n",
           rounds, atomic_load(&g_entries), atomic_load(&g_finished), atomic_load(&g_cancelled),
           atomic_load(&g_parks), atomic_load(&g_claims), atomic_load(&g_free_now),
           atomic_load(&g_free_later));
    sl_print();
    return 0;
}
