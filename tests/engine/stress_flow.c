/* stress_flow: host threads racing fulfillments, signals, ticks, cancel
 * requests, and breaks over a few workflow instances on the real clock,
 * with the ticker running, round after round, against the runtime. The
 * contract carries short deadlines, retries with waits, a signal, remedies
 * with their own retry, and a contract term, so lapses, retry waits, and
 * remedy passes land while other threads call in. It compares nothing; it
 * holds the invariants a host may lean on, built under TSan and under ASan
 * so a race or a leak fails it:
 *
 *   - each instance's events arrive with a gapless seq, one after another
 *   - nothing follows an instance's RECLAIMED event
 *   - Broken is final: no state change leaves it
 *   - each remedy starts at most once and ends once for every start
 *   - a hook's fulfill, signal, and break on its own instance are refused
 *   - a broken instance frees, and a stopped ticker starts again
 *
 * A break forfeits a receipt still in the pool's queue, and the receipt then
 * releases, yet the queued task keeps the instance's address and runs on it
 * when a worker reaches it. The runtime frees the instance without waiting
 * for that task, so the round drains the queue before it frees: every
 * worker is held at once by a barrier body, which cannot happen while an
 * older task is still queued or running. A body runs under its instance's
 * lock, so the barrier signs one instance for each worker
 *
 *   stress_flow [rounds] */
#include <geas/geas.h>

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { NINST = 4, NTHREADS = 8, NOPS = 120, NREMEDIES = 2, NWORKERS = 4 };

typedef struct Track {
    GeasContract* c;
    uint64_t last_seq;
    int is_reclaimed;
    int is_broken;
    int started[NREMEDIES];
    int ended[NREMEDIES];
} Track;

static GeasRuntime* g_rt;
static Track g_track[NINST];
static pthread_mutex_t g_track_mu = PTHREAD_MUTEX_INITIALIZER;
static atomic_int g_failures;

#define CHECK(cond, what) do { \
    if (!(cond)) { \
        atomic_fetch_add(&g_failures, 1); \
        fprintf(stderr, "[stress_flow] FAIL: %s (%s:%d)\n", what, __FILE__, __LINE__); \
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
    CHECK(!geas_cancel_requested(ctx), "a remedy reads no cancel on its own pass");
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
    { "p1", NULL, 1, body, 0 },
    { "sig", NULL, 1, NULL, -1 },
    { "p3", NULL, 1, body, 0 },
};
static const uint8_t k_kinds[] = { GEAS_KIND_PLEDGE, GEAS_KIND_PLEDGE, GEAS_KIND_SIGNAL,
                                   GEAS_KIND_PLEDGE };
static const GeasTermDesc k_terms[] = {
    { .retry_count = 2, .retry_every_ms = 1, .retry_backoff = 2.0, .nretry_on = 1,
      .retry_on = k_retry_on },
    { .within_ms = 40, .retry_count = 1, .retry_every_ms = 2 },
    { .within_ms = 60, .nafter = 1, .after = k_after_p0 },
    { .nafter = 1, .after = k_after_p0 },
};
static const GeasRemedyDesc k_remedies[NREMEDIES] = {
    { "undo0", NULL, 0, 1, remedy, { .retry_count = 1, .retry_every_ms = 1 } },
    { "undo3", NULL, 3, 0, remedy, { .within_ms = 50 } },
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
    .name = "FlowDrain", .shape_hash = 0x5159, .version = 1,
    .npledges = 1, .pledges = k_drain_pledges,
};

static const char* const k_subs[] = { "Pair" };
static const GeasContractDesc k_desc = {
    .name = "FlowStress", .shape_hash = 0x5158, .version = 1,
    .npledges = 4, .pledges = k_pledges, .nsubs = 1, .subs = k_subs,
    .pledge_kinds = k_kinds, .pledge_terms = k_terms,
    .nremedies = NREMEDIES, .remedies = k_remedies, .term_ms = 150,
};

static int remedy_index(const char* item) {
    if (!item) return -1;
    for (int r = 0; r < NREMEDIES; r++) {
        if (strcmp(item, k_remedies[r].name) == 0) return r;
    }
    return -1;
}

static void track_event(Track* t, const GeasEvent* e) {
    CHECK(!t->is_reclaimed, "no event after RECLAIMED");
    CHECK(t->last_seq == 0 || e->seq == t->last_seq + 1, "gapless seq");
    t->last_seq = e->seq;
    if (e->kind == GEAS_EVENT_RECLAIMED) t->is_reclaimed = 1;
    if (e->kind == GEAS_EVENT_STATE_CHANGED) {
        CHECK(!t->is_broken, "Broken is final");
        t->is_broken = e->new_state == GEAS_BROKEN;
    }
    int r = remedy_index(e->item);
    if (r < 0) return;
    if (e->kind == GEAS_EVENT_REMEDY_STARTED) t->started[r]++;
    if (e->kind == GEAS_EVENT_REMEDY_DONE || e->kind == GEAS_EVENT_REMEDY_FAILED) t->ended[r]++;
    CHECK(t->started[r] <= 1, "a remedy starts once");
    CHECK(t->ended[r] <= t->started[r], "a remedy ends after its start");
}

static void on_event(void* user, const GeasEvent* e) {
    (void)user;
    pthread_mutex_lock(&g_track_mu);
    for (int i = 0; i < NINST; i++) {
        if (g_track[i].c == e->instance) track_event(&g_track[i], e);
    }
    pthread_mutex_unlock(&g_track_mu);
    GeasValue out;
    GeasValue arg = int_val(2);
    CHECK(geas_pledge_fulfill_sync(e->instance, "p0", &arg, 1, NULL, 0, &out) == GEAS_ERR_STATE,
          "a hook's fulfill is refused");
    CHECK(geas_signal(e->instance, "sig", &arg, 1) == GEAS_ERR_STATE, "a hook's signal is refused");
    CHECK(geas_contract_break(e->instance) == GEAS_ERR_STATE, "a hook's break is refused");
}

static uint64_t step(uint64_t* s) {
    *s ^= *s << 13;
    *s ^= *s >> 7;
    *s ^= *s << 17;
    return *s;
}

static void fulfill_one(GeasContract* c, uint64_t* rng) {
    static const char* const k_names[] = { "p0", "p1", "p3" };
    const char* name = k_names[step(rng) % 3];
    GeasValue arg = int_val((int64_t)(step(rng) % 50));
    GeasValue out;
    if (step(rng) & 1) {
        (void)geas_pledge_fulfill_sync(c, name, &arg, 1, NULL, 0, &out);
        return;
    }
    GeasFuture* f = geas_pledge_fulfill(c, name, &arg, 1, NULL, 0);
    if (!f) return;
    (void)geas_future_wait(f, &out);
    CHECK(geas_future_release(f) == GEAS_OK, "a waited receipt releases");
}

static void read_one(GeasContract* c) {
    (void)geas_partial_count(c, GEAS_ITEM_BROKEN);
    (void)geas_partial_lapsed(c, "sig");
    (void)geas_contract_term_lapsed(c);
    (void)geas_remedy_state(c, "undo0");
    size_t n = geas_partial_remedy_count(c);
    for (size_t i = 0; i < n; i++) (void)geas_partial_remedy_status(c, i);
}

static void one_op(GeasContract* c, uint64_t* rng) {
    GeasValue arg = int_val((int64_t)(step(rng) % 9));
    const GeasValue* payload = NULL;
    switch (step(rng) % 9) {
    case 0: case 1: case 2: fulfill_one(c, rng); return;
    case 3: (void)geas_signal(c, "sig", &arg, 1); (void)geas_signal_payload(c, "sig", &payload); return;
    case 4: (void)geas_instance_tick(c); return;
    case 5: (void)geas_runtime_tick(g_rt); return;
    case 6: read_one(c); return;
    case 7: if (step(rng) % 10 == 0) (void)geas_contract_request_cancel(c); return;
    default: if (step(rng) % 30 == 0) (void)geas_contract_break(c);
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
        CHECK(geas_contract_sign(g_rt, "FlowDrain", NULL, 0, 0, &c[i]) == GEAS_OK, "sign the drain");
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

static void close_round(void) {
    for (int i = 0; i < NINST; i++) {
        GeasStatus b = geas_contract_break(g_track[i].c);
        CHECK(b == GEAS_OK || b == GEAS_ERR_STATE, "the closing break");
    }
    drain_queue();
    for (int i = 0; i < NINST; i++) {
        CHECK(geas_contract_free(g_track[i].c) == GEAS_OK, "a broken instance frees");
        pthread_mutex_lock(&g_track_mu);
        CHECK(g_track[i].is_reclaimed, "every instance was reclaimed");
        for (int r = 0; r < NREMEDIES; r++) {
            CHECK(g_track[i].ended[r] == g_track[i].started[r], "every started remedy ended");
        }
        pthread_mutex_unlock(&g_track_mu);
    }
}

static void round_once(int round) {
    pthread_mutex_lock(&g_track_mu);
    memset(g_track, 0, sizeof(g_track));
    pthread_mutex_unlock(&g_track_mu);
    for (int i = 0; i < NINST; i++) {
        GeasContract* c = NULL;
        CHECK(geas_contract_sign(g_rt, "FlowStress", NULL, 0, 0, &c) == GEAS_OK, "sign");
        pthread_mutex_lock(&g_track_mu);
        g_track[i].c = c;
        pthread_mutex_unlock(&g_track_mu);
    }
    pthread_t th[NTHREADS];
    for (uintptr_t t = 0; t < NTHREADS; t++) pthread_create(&th[t], NULL, worker, (void*)(t + round * 31 + 1));
    for (int t = 0; t < NTHREADS; t++) pthread_join(th[t], NULL);
    close_round();
    /* Every other round stops the ticker and starts it again */
    if (round % 2 == 0) return;
    CHECK(geas_runtime_stop_ticker(g_rt) == GEAS_OK, "the ticker stops");
    CHECK(geas_runtime_stop_ticker(g_rt) == GEAS_ERR_STATE, "a stopped ticker refuses a stop");
    CHECK(geas_runtime_start_ticker(g_rt, 1) == GEAS_OK, "the ticker starts again");
}

int main(int argc, char** argv) {
    int rounds = argc > 1 ? atoi(argv[1]) : 12;
    GeasRuntimeConfig cfg = { .max_threads = NWORKERS };
    if (geas_runtime_init(&cfg, &g_rt) != GEAS_OK) return 2;
    CHECK(geas_register_contract(g_rt, &k_desc) == GEAS_OK, "register");
    CHECK(geas_register_contract(g_rt, &k_drain_desc) == GEAS_OK, "register the drain");
    CHECK(geas_runtime_set_event_hook(g_rt, on_event, NULL) == GEAS_OK, "hook");
    CHECK(geas_runtime_start_ticker(g_rt, 1) == GEAS_OK, "the ticker starts");
    CHECK(geas_runtime_start_ticker(g_rt, 1) == GEAS_ERR_STATE, "a running ticker refuses a start");
    for (int r = 0; r < rounds; r++) round_once(r);
    /* Shutdown stops the running ticker itself */
    geas_runtime_shutdown(g_rt);
    int failures = atomic_load(&g_failures);
    if (failures) {
        fprintf(stderr, "[stress_flow] %d failure(s)\n", failures);
        return 1;
    }
    printf("[stress_flow] ok: %d rounds\n", rounds);
    return 0;
}
