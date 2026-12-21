/* stress_core: host threads racing fulfillments, receipts, reads, and breaks
 * over a few shared instances, round after round, against the runtime. It
 * compares nothing; it holds the invariants a host may lean on, built under
 * TSan and under ASan so a race or a leak fails it:
 *
 *   - each instance's events arrive with a gapless seq, one after another
 *   - nothing follows an instance's RECLAIMED event, and nothing arrives
 *     once its free returned
 *   - a hook's fulfill, break, and free on its own instance are refused
 *   - a broken instance with every receipt released frees at once
 *
 * A break forfeits a receipt still in the pool's queue, and the receipt then
 * releases while its task waits for a worker. The task holds the instance's
 * memory until it ran, so each round frees every instance right after its
 * closing break with the pool still busy, a free that meets work still
 * running tried again until that work is done, and ends a burst instance
 * whose receipts are all still queued: broken, its receipts released, and
 * freed at once
 *
 *   stress_core [rounds] */
#include <geas/geas.h>

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { NINST = 4, NTHREADS = 8, NOPS = 150, NWORKERS = 4, NBURST = 12 };

typedef struct Track {
    GeasContract* c;
    uint64_t last_seq;
    int is_reclaimed;
    int is_freed;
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

/* The burst's own name keeps an address a freed instance left from reading
 * as a tracked one */
static const GeasContractDesc k_burst_desc = {
    .name = "StressBurst", .shape_hash = 0x515B, .version = 1,
    .npledges = 4, .pledges = k_pledges, .nsubs = 1, .subs = k_subs,
};

static void track_event(const GeasEvent* e) {
    if (!e->contract || strcmp(e->contract, k_desc.name) != 0) return;
    pthread_mutex_lock(&g_track_mu);
    for (int i = 0; i < NINST; i++) {
        Track* t = &g_track[i];
        if (t->c != e->instance) continue;
        CHECK(!t->is_freed, "no event after the free");
        CHECK(!t->is_reclaimed, "no event after RECLAIMED");
        CHECK(t->last_seq == 0 || e->seq == t->last_seq + 1, "gapless seq");
        t->last_seq = e->seq;
        if (e->kind == GEAS_EVENT_RECLAIMED) t->is_reclaimed = 1;
    }
    pthread_mutex_unlock(&g_track_mu);
}

static void on_event(void* user, const GeasEvent* e) {
    (void)user;
    track_event(e);
    GeasValue out;
    GeasValue arg = int_val(0);
    CHECK(geas_pledge_fulfill_sync(e->instance, "p0", &arg, 1, NULL, 0, &out) == GEAS_ERR_STATE,
          "a hook's fulfill is refused");
    CHECK(geas_contract_break(e->instance) == GEAS_ERR_STATE, "a hook's break is refused");
    CHECK(geas_contract_free(e->instance) == GEAS_ERR_STATE, "a hook's free is refused");
}

/* A free that meets a body, a retry wait, or a pass another thread still
 * carries answers GEAS_ERR_STATE and is tried again, ten seconds at most;
 * queued tasks never hold it back */
static GeasStatus free_soon(GeasContract* c) {
    GeasStatus st = geas_contract_free(c);
    for (int i = 0; i < 10000 && st == GEAS_ERR_STATE; i++) {
        struct timespec delay = { 0, 1000000 };
        nanosleep(&delay, NULL);
        st = geas_contract_free(c);
    }
    return st;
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

/* An instance whose receipts are all queued, broken, released, and freed
 * at once while the pool is still busy with them */
static void burst_once(void) {
    GeasContract* c = NULL;
    CHECK(geas_contract_sign(g_rt, k_burst_desc.name, NULL, 0, 0, &c) == GEAS_OK, "sign the burst");
    if (!c) return;
    GeasFuture* f[NBURST] = { 0 };
    GeasValue arg = int_val(2);
    for (int i = 0; i < NBURST; i++) f[i] = geas_pledge_fulfill(c, "p0", &arg, 1, NULL, 0);
    CHECK(geas_contract_break(c) == GEAS_OK, "the burst breaks");
    for (int i = 0; i < NBURST; i++) {
        GeasValue out;
        if (!f[i]) continue;
        (void)geas_future_wait(f[i], &out);
        CHECK(geas_future_release(f[i]) == GEAS_OK, "a burst receipt releases");
    }
    CHECK(geas_contract_free(c) == GEAS_OK, "the burst frees at once");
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
    for (int i = 0; i < NINST; i++) {
        CHECK(free_soon(g_track[i].c) == GEAS_OK, "a broken instance frees");
        pthread_mutex_lock(&g_track_mu);
        g_track[i].is_freed = 1;
        CHECK(g_track[i].is_reclaimed, "every instance was reclaimed");
        pthread_mutex_unlock(&g_track_mu);
    }
    burst_once();
}

int main(int argc, char** argv) {
    int rounds = argc > 1 ? atoi(argv[1]) : 20;
    GeasRuntimeConfig cfg = { .max_threads = NWORKERS };
    if (geas_runtime_init(&cfg, &g_rt) != GEAS_OK) return 2;
    CHECK(geas_register_contract(g_rt, &k_desc) == GEAS_OK, "register");
    CHECK(geas_register_contract(g_rt, &k_burst_desc) == GEAS_OK, "register the burst");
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
