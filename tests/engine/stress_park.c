/* stress_park: host threads racing parks, autoparks, claims, releases,
 * breaks, and fulfillments over a few workflow instances and one store
 * file on the real clock, with the ticker running, round after round,
 * against the runtime. A claimer that wins a row drives the instance it got
 * and either parks it back and lets it go, so the row changes hands while
 * the others still reach for it, or keeps it to the end of the round. Each
 * round then lets every instance go, reads which keys still hold a row,
 * and sends every thread after every key at once. It compares nothing; it
 * holds the rules a host leans on, built under TSan and under ASan so a
 * race or a leak fails it:
 *
 *   - each instance's events arrive with a gapless seq, one after another
 *   - an instance ends once, RECLAIMED or RELEASED, and nothing follows
 *   - RELEASED is emitted once, for the one release that answered OK, and
 *     never on an instance a break ended; a break never ends a released one
 *   - after its own release a thread's fulfill, park, break, second
 *     release, and cancel request are all refused, and after its own break
 *     its park and its release
 *   - a park answers OK or the refusal of a running body, and a claim
 *     answers OK, GEAS_ERR_NAME, or GEAS_ERR_STATE for a row rewritten
 *     under it
 *   - a key with a row and nobody writing goes to exactly one of the
 *     claimers racing for it, the rest find nothing, and a key with no row
 *     goes to none
 *   - a hook's park, release, and break on its own instance are refused
 *
 * A pooled task keeps its instance's address, so every free of an instance
 * the pool may still hold waits for the queue to drain: every worker is
 * held at once by a barrier body, one instance for each worker. A claimed
 * instance takes synchronous fulfillments alone, so it frees at once
 *
 *   stress_park STORE [rounds] */
#include <geas/geas.h>

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { NINST = 4, NTHREADS = 8, NOPS = 60, NWORKERS = 4, NKEPT = 8, MAX_TRACKS = 512 };

typedef struct Track {
    GeasContract* c;
    uint64_t last_seq;
    int released;
    int reclaimed;
    int is_broken;
    int break_ok;
    int release_ok;
} Track;

/* The claimed instances one thread keeps to the end of the round */
typedef struct Kept {
    GeasContract* c[NKEPT + NINST];
    int n;
} Kept;

static GeasRuntime* g_rt;
static const char* g_dsn;
static GeasContract* g_inst[NINST];
static char g_keys[NINST][32];
static Track g_track[MAX_TRACKS];
static pthread_mutex_t g_track_mu = PTHREAD_MUTEX_INITIALIZER;
static Kept g_kept[NTHREADS];
static atomic_int g_wins[NINST];
static pthread_barrier_t g_gate;
static atomic_int g_failures;
static atomic_int g_claims;
static atomic_int g_handoffs;
static atomic_int g_releases;
static atomic_int g_breaks;

#define CHECK(cond, what) do { \
    if (!(cond)) { \
        atomic_fetch_add(&g_failures, 1); \
        fprintf(stderr, "[stress_park] FAIL: %s (%s:%d)\n", what, __FILE__, __LINE__); \
    } \
} while (0)

static GeasValue int_val(int64_t i) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_INT;
    v.as.i = i;
    return v;
}

/* Ok on an even argument, an Err of variant 0 on an odd one, and a status
 * failure the retry runs again on a multiple of five */
static GeasStatus body(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    int64_t n = nargs > 0 ? args[0].as.i : 0;
    if (n % 5 == 0) return GEAS_ERR_TYPE;
    GeasValue* box = geas_box(ctx);
    if (!box) return GEAS_ERR_OOM;
    memset(box, 0, sizeof(*box));
    if (n & 1) box->ty = GEAS_TY_SUM;
    else *box = int_val(n);
    memset(out, 0, sizeof(*out));
    out->ty = GEAS_TY_RESULT;
    out->tag = (n & 1) ? 1 : 0;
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

static const uint32_t k_retry_on[] = { 0 };
static const GeasItemRef k_after_p0[] = { { GEAS_REF_PLEDGE, 0 } };
static const GeasPledgeDesc k_pledges[] = {
    { "p0", NULL, 1, body, -1 },
    { "p1", NULL, 1, body, -1 },
    { "sig", NULL, 1, NULL, -1 },
    { "p3", NULL, 1, body, -1 },
};
static const uint8_t k_kinds[] = { GEAS_KIND_PLEDGE, GEAS_KIND_PLEDGE, GEAS_KIND_SIGNAL,
                                   GEAS_KIND_PLEDGE };
static const GeasTermDesc k_terms[] = {
    { .retry_count = 2, .retry_every_ms = 1, .retry_backoff = 2.0, .nretry_on = 1,
      .retry_on = k_retry_on },
    { .within_ms = 400, .retry_count = 1, .retry_every_ms = 2 },
    { .nafter = 1, .after = k_after_p0 },
    { .nafter = 1, .after = k_after_p0 },
};
static const GeasRemedyDesc k_remedies[] = {
    { "undo0", NULL, 0, 1, remedy, { .retry_count = 1, .retry_every_ms = 1 } },
    { "undo3", NULL, 3, 0, remedy, { .within_ms = 50 } },
};
static const GeasContractDesc k_desc = {
    .name = "ParkStress", .shape_hash = 0x5160, .version = 1,
    .npledges = 4, .pledges = k_pledges, .pledge_kinds = k_kinds, .pledge_terms = k_terms,
    .nremedies = 2, .remedies = k_remedies,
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

static void track_event(Track* t, const GeasEvent* e) {
    CHECK(!t->released && !t->reclaimed, "no event after RECLAIMED or RELEASED");
    CHECK(t->last_seq == 0 || e->seq == t->last_seq + 1, "gapless seq");
    t->last_seq = e->seq;
    if (e->kind == GEAS_EVENT_RECLAIMED) t->reclaimed++;
    if (e->kind == GEAS_EVENT_RELEASED) t->released++;
    if (e->kind != GEAS_EVENT_STATE_CHANGED) return;
    CHECK(!t->is_broken, "Broken is final");
    t->is_broken = e->new_state == GEAS_BROKEN;
}

static void on_event(void* user, const GeasEvent* e) {
    (void)user;
    pthread_mutex_lock(&g_track_mu);
    Track* t = track_of(e->instance);
    if (t) track_event(t, e);
    pthread_mutex_unlock(&g_track_mu);
    CHECK(geas_instance_park(e->instance, g_dsn, "hook") == GEAS_ERR_STATE, "a hook's park is refused");
    CHECK(geas_contract_release(e->instance) == GEAS_ERR_STATE, "a hook's release is refused");
    CHECK(geas_contract_break(e->instance) == GEAS_ERR_STATE, "a hook's break is refused");
}

/* Notes an ending call that answered OK on the handle's track */
static void note_ok(GeasContract* c, int is_release) {
    pthread_mutex_lock(&g_track_mu);
    Track* t = track_of(c);
    if (t && is_release) t->release_ok++;
    if (t && !is_release) t->break_ok++;
    pthread_mutex_unlock(&g_track_mu);
    atomic_fetch_add(is_release ? &g_releases : &g_breaks, 1);
}

/* Holds a finished instance to its one ending, then forgets and frees it */
static void retire(GeasContract* c) {
    pthread_mutex_lock(&g_track_mu);
    Track* t = track_of(c);
    if (t) {
        CHECK(t->released + t->reclaimed == 1, "an instance ends exactly once");
        CHECK(t->release_ok == t->released, "RELEASED once, for the release that answered OK");
        CHECK((t->break_ok > 0) == (t->reclaimed == 1), "RECLAIMED exactly for a break that answered OK");
        t->c = NULL;
    }
    pthread_mutex_unlock(&g_track_mu);
    CHECK(geas_contract_free(c) == GEAS_OK, "an ended instance frees");
}

/* ---- the ops ---- */

static uint64_t step(uint64_t* s) {
    *s ^= *s << 13;
    *s ^= *s >> 7;
    *s ^= *s << 17;
    return *s;
}

static void fulfill_one(GeasContract* c, uint64_t* rng, int is_sync) {
    static const char* const k_names[] = { "p0", "p1", "p3" };
    const char* name = k_names[step(rng) % 3];
    GeasValue arg = int_val((int64_t)(step(rng) % 50));
    GeasValue out;
    if (is_sync) {
        (void)geas_pledge_fulfill_sync(c, name, &arg, 1, NULL, 0, &out);
        return;
    }
    GeasFuture* f = geas_pledge_fulfill(c, name, &arg, 1, NULL, 0);
    if (!f) return;
    (void)geas_future_wait(f, &out);
    CHECK(geas_future_release(f) == GEAS_OK, "a waited receipt releases");
}

static void release_one(GeasContract* c, const char* key) {
    GeasStatus st = geas_contract_release(c);
    CHECK(st == GEAS_OK || st == GEAS_ERR_STATE, "a release answers OK or STATE");
    if (st != GEAS_OK) return;
    note_ok(c, 1);
    GeasValue arg = int_val(2);
    GeasValue out;
    CHECK(geas_pledge_fulfill_sync(c, "p0", &arg, 1, NULL, 0, &out) == GEAS_ERR_STATE, "fulfill after release");
    CHECK(geas_instance_park(c, g_dsn, key) == GEAS_ERR_STATE, "park after release");
    CHECK(geas_contract_break(c) == GEAS_ERR_STATE, "break after release");
    CHECK(geas_contract_release(c) == GEAS_ERR_STATE, "a second release");
    CHECK(geas_contract_request_cancel(c) == GEAS_ERR_STATE, "a request after release");
}

static void break_one(GeasContract* c, const char* key) {
    GeasStatus st = geas_contract_break(c);
    CHECK(st == GEAS_OK || st == GEAS_ERR_STATE, "a break answers OK or STATE");
    if (st != GEAS_OK) return;
    note_ok(c, 0);
    CHECK(geas_instance_park(c, g_dsn, key) == GEAS_ERR_STATE, "park after break");
    CHECK(geas_contract_release(c) == GEAS_ERR_STATE, "release after break");
}

static void park_one(GeasContract* c, const char* key) {
    GeasStatus st = geas_instance_park(c, g_dsn, key);
    CHECK(st == GEAS_OK || st == GEAS_ERR_STATE, "a park answers OK or STATE");
}

/* A claim of one key. The winner drives what it got, then parks it back
 * and lets it go, or keeps it for the round's end */
static void claim_one(int slot, uint64_t* rng, Kept* kept) {
    GeasContract* c = NULL;
    GeasStatus st = geas_instance_claim(g_rt, g_dsn, g_keys[slot], 0, &c);
    CHECK(st == GEAS_OK || st == GEAS_ERR_NAME || st == GEAS_ERR_STATE, "a claim answers OK, NAME, or STATE");
    CHECK((st == GEAS_OK) == (c != NULL), "a claim hands back an instance exactly when it wins");
    if (!c) return;
    atomic_fetch_add(&g_claims, 1);
    fulfill_one(c, rng, 1);
    if (kept->n < NKEPT && step(rng) % 2) {
        kept->c[kept->n++] = c;
        return;
    }
    CHECK(geas_instance_park(c, g_dsn, g_keys[slot]) == GEAS_OK, "a claimed instance parks back");
    CHECK(geas_contract_release(c) == GEAS_OK, "and is released");
    note_ok(c, 1);
    atomic_fetch_add(&g_handoffs, 1);
    retire(c);
}

static void one_op(uint64_t* rng, Kept* kept) {
    int slot = (int)(step(rng) % NINST);
    GeasContract* c = g_inst[slot];
    GeasValue arg = int_val((int64_t)(step(rng) % 9));
    switch (step(rng) % 12) {
    case 0: case 1: fulfill_one(c, rng, (int)(step(rng) & 1)); return;
    case 2: (void)geas_signal(c, "sig", &arg, 1); return;
    case 3: (void)geas_instance_tick(c); (void)geas_runtime_tick(g_rt); return;
    case 4: case 5: park_one(c, g_keys[slot]); return;
    case 6: (void)geas_contract_set_autopark(c, step(rng) % 3 ? g_dsn : NULL, g_keys[slot]); return;
    case 7: case 8: claim_one(slot, rng, kept); return;
    case 9: (void)geas_contract_state(c); (void)geas_partial_count(c, GEAS_ITEM_BROKEN); return;
    case 10: if (step(rng) % 6 == 0) release_one(c, g_keys[slot]); return;
    default: if (step(rng) % 12 == 0) break_one(c, g_keys[slot]);
    }
}

static void* worker(void* arg) {
    uintptr_t id = (uintptr_t)arg;
    uint64_t rng = 0x9E3779B97F4A7C15ull ^ (id * 0x100000001B3ull);
    Kept* kept = &g_kept[id % NTHREADS];
    for (int i = 0; i < NOPS; i++) one_op(&rng, kept);
    return NULL;
}

/* Every thread after every key at once, each from a different first key */
static void* claimer(void* arg) {
    uintptr_t id = (uintptr_t)arg;
    Kept* kept = &g_kept[id];
    pthread_barrier_wait(&g_gate);
    for (int i = 0; i < NINST; i++) {
        int slot = (int)((id + (uintptr_t)i) % NINST);
        GeasContract* c = NULL;
        GeasStatus st = geas_instance_claim(g_rt, g_dsn, g_keys[slot], 0, &c);
        CHECK(st == GEAS_OK || st == GEAS_ERR_NAME, "a quiet key answers OK or NAME");
        if (!c) continue;
        atomic_fetch_add(&g_wins[slot], 1);
        kept->c[kept->n++] = c;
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
    for (int i = 0; i < 10000 && atomic_load(&g_drain_in) < NWORKERS; i++) {
        struct timespec delay = { 0, 1000000 };
        nanosleep(&delay, NULL);
    }
    CHECK(atomic_load(&g_drain_in) >= NWORKERS, "every worker reaches the drain");
    memset(out, 0, sizeof(*out));
    out->ty = GEAS_TY_RESULT;
    return GEAS_OK;
}

static const GeasPledgeDesc k_drain_pledges[] = { { "d", NULL, 0, drain_body, -1 } };
static const GeasContractDesc k_drain_desc = {
    .name = "ParkDrain", .shape_hash = 0x5161, .version = 1,
    .npledges = 1, .pledges = k_drain_pledges,
};

/* Every task queued before this call has finished once it returns */
static void drain_queue(void) {
    GeasContract* c[NWORKERS] = { 0 };
    GeasFuture* f[NWORKERS] = { 0 };
    atomic_store(&g_drain_in, 0);
    for (int i = 0; i < NWORKERS; i++) {
        CHECK(geas_contract_sign(g_rt, "ParkDrain", NULL, 0, 0, &c[i]) == GEAS_OK, "sign the drain");
        if (c[i]) f[i] = geas_pledge_fulfill(c[i], "d", NULL, 0, NULL, 0);
    }
    for (int i = 0; i < NWORKERS; i++) {
        GeasValue out;
        CHECK(f[i] && geas_future_wait(f[i], &out) == GEAS_OK, "the drain runs");
        CHECK(f[i] && geas_future_release(f[i]) == GEAS_OK, "the drain releases");
        if (!c[i]) continue;
        break_one(c[i], "drain");
        retire(c[i]);
    }
}

/* ---- a round ---- */

/* Breaks and frees every claimed instance the threads kept */
static void close_kept(void) {
    for (int t = 0; t < NTHREADS; t++) {
        for (int i = 0; i < g_kept[t].n; i++) {
            GeasStatus st = geas_contract_break(g_kept[t].c[i]);
            CHECK(st == GEAS_OK, "a kept instance breaks");
            if (st == GEAS_OK) note_ok(g_kept[t].c[i], 0);
            retire(g_kept[t].c[i]);
        }
        g_kept[t].n = 0;
    }
}

static int is_ended(GeasContract* c) {
    pthread_mutex_lock(&g_track_mu);
    Track* t = track_of(c);
    int is_done = t && (t->released || t->reclaimed);
    pthread_mutex_unlock(&g_track_mu);
    return is_done;
}

/* Parks and releases every instance still held, then frees them all */
static void let_go_all(void) {
    for (int i = 0; i < NINST; i++) {
        if (is_ended(g_inst[i])) continue;
        CHECK(geas_instance_park(g_inst[i], g_dsn, g_keys[i]) == GEAS_OK, "a quiet instance parks");
        release_one(g_inst[i], g_keys[i]);
    }
    for (int i = 0; i < NINST; i++) retire(g_inst[i]);
}

/* 1 when the key holds a row: a resume reads it and takes nothing */
static int has_row(const char* key) {
    GeasContract* c = NULL;
    GeasStatus st = geas_instance_resume(g_rt, g_dsn, key, 0, &c);
    CHECK(st == GEAS_OK || st == GEAS_ERR_NAME, "a quiet key resumes or holds no row");
    if (!c) return 0;
    CHECK(geas_contract_release(c) == GEAS_OK, "the read instance is released");
    note_ok(c, 1);
    retire(c);
    return 1;
}

/* A key with a row goes to exactly one racing claimer, one with none to none */
static void claim_race(void) {
    int rows[NINST];
    pthread_t th[NTHREADS];
    for (int i = 0; i < NINST; i++) {
        rows[i] = has_row(g_keys[i]);
        atomic_store(&g_wins[i], 0);
    }
    pthread_barrier_init(&g_gate, NULL, NTHREADS);
    for (uintptr_t t = 0; t < NTHREADS; t++) pthread_create(&th[t], NULL, claimer, (void*)t);
    for (int t = 0; t < NTHREADS; t++) pthread_join(th[t], NULL);
    pthread_barrier_destroy(&g_gate);
    for (int i = 0; i < NINST; i++) {
        CHECK(atomic_load(&g_wins[i]) == rows[i], "one winner for a row, none for no row");
        CHECK(!has_row(g_keys[i]), "a claimed row is gone");
    }
    close_kept();
}

static void round_once(int round) {
    pthread_t th[NTHREADS];
    for (int i = 0; i < NINST; i++) {
        snprintf(g_keys[i], sizeof(g_keys[i]), "r%d-k%d", round, i);
        CHECK(geas_contract_sign(g_rt, "ParkStress", NULL, 0, 0, &g_inst[i]) == GEAS_OK, "sign");
        CHECK(geas_instance_park(g_inst[i], g_dsn, g_keys[i]) == GEAS_OK, "a signed instance parks");
    }
    for (uintptr_t t = 0; t < NTHREADS; t++) {
        pthread_create(&th[t], NULL, worker, (void*)(t + (uintptr_t)round * NTHREADS));
    }
    for (int t = 0; t < NTHREADS; t++) pthread_join(th[t], NULL);
    close_kept();
    drain_queue();
    let_go_all();
    claim_race();
}

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: stress_park STORE [rounds]\n");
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
        fprintf(stderr, "[stress_park] %d failure(s)\n", failures);
        return 1;
    }
    printf("[stress_park] ok: %d rounds, %d claims won, %d handed on, %d releases, %d breaks\n",
           rounds, atomic_load(&g_claims), atomic_load(&g_handoffs), atomic_load(&g_releases),
           atomic_load(&g_breaks));
    return 0;
}
