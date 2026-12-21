/* stress_core: host threads racing fulfillments, receipts, reads, and breaks
 * over a few shared instances, round after round, against the runtime. It
 * compares nothing; it holds the invariants a host may lean on, built under
 * TSan and under ASan so a race or a leak fails it:
 *
 *   - each instance's events arrive with a gapless seq, one after another
 *   - nothing follows an instance's RECLAIMED event
 *   - a hook's fulfill, break, and free on its own instance are refused
 *   - a broken instance with every receipt released frees
 *
 * A break forfeits a receipt still in the pool's queue, and the receipt then
 * releases, yet the queued task keeps the instance's address and runs on it
 * when a worker reaches it. The runtime frees the instance without waiting
 * for that task, so the round drains the queue before it frees: every
 * worker is held at once by a barrier body on an instance of its own, which
 * cannot happen while an older task is still queued or running
 *
 *   stress_core [rounds] */
#include <geas/geas.h>

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { NINST = 4, NTHREADS = 8, NOPS = 150, NWORKERS = 4 };

typedef struct Track {
    GeasContract* c;
    uint64_t last_seq;
    int is_reclaimed;
} Track;

static GeasRuntime* g_rt;
static Track g_track[NINST];
static pthread_mutex_t g_track_mu = PTHREAD_MUTEX_INITIALIZER;
static atomic_int g_failures;

#define CHECK(cond, what) do { \
    if (!(cond)) { \
        atomic_fetch_add(&g_failures, 1); \
        fprintf(stderr, "[stress_core] FAIL: %s (%s:%d)\n", what, __FILE__, __LINE__); \
    } \
} while (0)

static GeasValue int_val(int64_t i) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_INT;
    v.as.i = i;
    return v;
}

/* Ok on an even argument, Err on an odd one, and a nested fulfillment of
 * p0 when the argument is a multiple of seven */
static GeasStatus body(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    int64_t n = nargs > 0 ? args[0].as.i : 0;
    if (n % 7 == 3) {
        GeasValue inner;
        GeasValue arg = int_val(2);
        (void)geas_pledge_fulfill_sync(ctx, "p0", &arg, 1, NULL, 0, &inner);
    }
    GeasValue* box = geas_box(ctx);
    if (!box) return GEAS_ERR_OOM;
    *box = int_val(n);
    memset(out, 0, sizeof(*out));
    out->ty = GEAS_TY_RESULT;
    out->tag = (n & 1) ? 1 : 0;
    out->as.box = box;
    return GEAS_OK;
}

static const GeasPledgeDesc k_pledges[] = {
    { "p0", NULL, 1, body, -1 },
    { "p1", NULL, 1, body, 0 },
    { "p2", NULL, 1, body, 0 },
    { "p3", NULL, 1, body, -1 },
};
static const char* const k_subs[] = { "Pair" };
static const GeasContractDesc k_desc = {
    .name = "Stress", .shape_hash = 0x5157, .version = 1,
    .npledges = 4, .pledges = k_pledges, .nsubs = 1, .subs = k_subs,
};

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
    .name = "StressDrain", .shape_hash = 0x515A, .version = 1,
    .npledges = 1, .pledges = k_drain_pledges,
};

static void on_event(void* user, const GeasEvent* e) {
    (void)user;
    pthread_mutex_lock(&g_track_mu);
    for (int i = 0; i < NINST; i++) {
        Track* t = &g_track[i];
        if (t->c != e->instance) continue;
        CHECK(!t->is_reclaimed, "no event after RECLAIMED");
        CHECK(t->last_seq == 0 || e->seq == t->last_seq + 1, "gapless seq");
        t->last_seq = e->seq;
        if (e->kind == GEAS_EVENT_RECLAIMED) t->is_reclaimed = 1;
    }
    pthread_mutex_unlock(&g_track_mu);
    GeasValue out;
    GeasValue arg = int_val(0);
    CHECK(geas_pledge_fulfill_sync(e->instance, "p0", &arg, 1, NULL, 0, &out) == GEAS_ERR_STATE,
          "a hook's fulfill is refused");
    CHECK(geas_contract_break(e->instance) == GEAS_ERR_STATE, "a hook's break is refused");
    CHECK(geas_contract_free(e->instance) == GEAS_ERR_STATE, "a hook's free is refused");
}

static uint64_t step(uint64_t* s) {
    *s ^= *s << 13;
    *s ^= *s >> 7;
    *s ^= *s << 17;
    return *s;
}

static void one_op(GeasContract* c, uint64_t* rng) {
    char name[4] = { 'p', (char)('0' + step(rng) % 4), 0, 0 };
    GeasValue arg = int_val((int64_t)(step(rng) % 50));
    GeasValue out;
    switch (step(rng) % 6) {
    case 0:
    case 1:
        (void)geas_pledge_fulfill_sync(c, name, &arg, 1, NULL, 0, &out);
        return;
    case 2: {
        GeasFuture* f = geas_pledge_fulfill(c, name, &arg, 1, NULL, 0);
        if (!f) return;
        (void)geas_future_wait(f, &out);
        CHECK(geas_future_release(f) == GEAS_OK, "a waited receipt releases");
        return;
    }
    case 3:
        (void)geas_partial_count(c, GEAS_ITEM_FULFILLED);
        (void)geas_partial_nerrors(c);
        return;
    case 4:
        (void)geas_contract_state(c);
        return;
    default:
        if (step(rng) % 40 == 0) (void)geas_contract_break(c);
    }
}

static void* worker(void* arg) {
    uint64_t rng = 0x9E3779B97F4A7C15ull ^ (uint64_t)(uintptr_t)arg;
    for (int i = 0; i < NOPS; i++) one_op(g_track[step(&rng) % NINST].c, &rng);
    return NULL;
}

/* Every task queued before this call has finished once it returns */
static void drain_queue(void) {
    GeasContract* c[NWORKERS] = { 0 };
    GeasFuture* f[NWORKERS] = { 0 };
    atomic_store(&g_drain_in, 0);
    for (int i = 0; i < NWORKERS; i++) {
        CHECK(geas_contract_sign(g_rt, "StressDrain", NULL, 0, 0, &c[i]) == GEAS_OK, "sign the drain");
        if (c[i]) f[i] = geas_pledge_fulfill(c[i], "d", NULL, 0, NULL, 0);
    }
    for (int i = 0; i < NWORKERS; i++) {
        GeasValue out;
        CHECK(f[i] && geas_future_wait(f[i], &out) == GEAS_OK, "the drain runs");
        CHECK(f[i] && geas_future_release(f[i]) == GEAS_OK, "the drain releases");
        if (!c[i]) continue;
        (void)geas_contract_break(c[i]);
        CHECK(geas_contract_free(c[i]) == GEAS_OK, "the drain frees");
    }
}

static void round_once(void) {
    memset(g_track, 0, sizeof(g_track));
    for (int i = 0; i < NINST; i++) {
        GeasContract* c = NULL;
        CHECK(geas_contract_sign(g_rt, "Stress", NULL, 0, 0, &c) == GEAS_OK, "sign");
        pthread_mutex_lock(&g_track_mu);
        g_track[i].c = c;
        pthread_mutex_unlock(&g_track_mu);
    }
    pthread_t th[NTHREADS];
    for (uintptr_t t = 0; t < NTHREADS; t++) pthread_create(&th[t], NULL, worker, (void*)(t + 1));
    for (int t = 0; t < NTHREADS; t++) pthread_join(th[t], NULL);
    for (int i = 0; i < NINST; i++) {
        GeasStatus b = geas_contract_break(g_track[i].c);
        CHECK(b == GEAS_OK || b == GEAS_ERR_STATE, "the closing break");
    }
    drain_queue();
    for (int i = 0; i < NINST; i++) {
        CHECK(geas_contract_free(g_track[i].c) == GEAS_OK, "a broken instance frees");
        CHECK(g_track[i].is_reclaimed, "every instance was reclaimed");
    }
}

int main(int argc, char** argv) {
    int rounds = argc > 1 ? atoi(argv[1]) : 20;
    GeasRuntimeConfig cfg = { .max_threads = NWORKERS };
    if (geas_runtime_init(&cfg, &g_rt) != GEAS_OK) return 2;
    CHECK(geas_register_contract(g_rt, &k_desc) == GEAS_OK, "register");
    CHECK(geas_register_contract(g_rt, &k_drain_desc) == GEAS_OK, "register the drain");
    CHECK(geas_runtime_set_event_hook(g_rt, on_event, NULL) == GEAS_OK, "hook");
    for (int r = 0; r < rounds; r++) round_once();
    geas_runtime_shutdown(g_rt);
    int failures = atomic_load(&g_failures);
    if (failures) {
        fprintf(stderr, "[stress_core] %d failure(s)\n", failures);
        return 1;
    }
    printf("[stress_core] ok: %d rounds\n", rounds);
    return 0;
}
