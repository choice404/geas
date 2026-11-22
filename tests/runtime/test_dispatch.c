/* test_dispatch.c: first class pledge values end to end. skeleton/dispatch.geas
 * is built by the compiler into a module whose Dispatch holds three step
 * pledges this host binds, each under a retry term, and whose Relay signs a
 * Dispatch in its own body and walks the steps through pledge values taken
 * off that instance. A call through a value is the call on the instance, so
 * this host holds it to what a host call meets: a step answering Busy is
 * tried again on its own term with the delay the term names, a step that
 * stays Busy latches Broken on the Dispatch and ends the walk with its Err
 * through '?', and every latch lands on the instance the value is bound to,
 * which settle reads back off that instance's partial surface.
 *
 * A Relay whose forward landed parks into a store of its own and is claimed
 * in a fresh runtime with its latch intact, since a pledge value lives only
 * inside a body and never reaches the row. The last part runs one Relay from
 * many threads, each forward signing and walking a Dispatch of its own while
 * the others wait on the Relay's lock, and an instance per thread, which the
 * TSan build of this gate runs. */

#ifndef TEST_NAME
#define TEST_NAME "test_dispatch"
#endif
#include "cart_util.h"

#define DISPATCH_SO "target/geas-out/libdispatch.geas.so"

/* The variant indices of StepError */
#define BUSY 0

/* The retry delay every step term names */
#define STEP_DELAY_MS 50

/* The threads and the runs each makes in the hammer */
#define HAMMER_THREADS 8
#define HAMMER_RUNS 40

/* ---- the host bodies the steps run ---- */

/* One step: how it moves the job, how many more attempts answer Busy, and
 * how many attempts it saw */
typedef struct Step {
    const char* name;
    int64_t add;
    int64_t times;
    atomic_int busy_left;
    atomic_int attempts;
} Step;

static Step g_fetch = { "fetch", 1, 1, 0, 0 };
static Step g_shape = { "shape", 0, 2, 0, 0 };
static Step g_store = { "store", 3, 1, 0, 0 };

/* job * times + add, or Err(Busy) while the step still owes a Busy */
static GeasStatus fn_step(void* user, void* ctx, const GeasValue* args, size_t n,
                          GeasValue* out) {
    Step* step = (Step*)user;
    if (n != 1 || args[0].ty != GEAS_TY_INT) return GEAS_ERR_TYPE;
    atomic_fetch_add(&step->attempts, 1);
    if (atomic_load(&step->busy_left) > 0) {
        atomic_fetch_sub(&step->busy_left, 1);
        return err_variant((GeasContract*)ctx, BUSY, out);
    }
    return ok_int((GeasContract*)ctx, args[0].as.i * step->times + step->add, out);
}

static void steps_reset(void) {
    Step* steps[] = { &g_fetch, &g_shape, &g_store };
    for (int i = 0; i < 3; i++) {
        atomic_store(&steps[i]->busy_left, 0);
        atomic_store(&steps[i]->attempts, 0);
    }
    sleeps_reset();
}

static GeasRuntime* dispatch_runtime(void) {
    GeasRuntime* rt = fake_runtime();
    if (!rt) return NULL;
    int ok = geas_module_load(rt, DISPATCH_SO) == GEAS_OK &&
             geas_pledge_bind_user(rt, "Dispatch.fetch", fn_step, &g_fetch) == GEAS_OK &&
             geas_pledge_bind_user(rt, "Dispatch.shape", fn_step, &g_shape) == GEAS_OK &&
             geas_pledge_bind_user(rt, "Dispatch.store", fn_step, &g_store) == GEAS_OK;
    CHECK(ok, "load the dispatch module and bind the steps");
    if (!ok) {
        geas_runtime_shutdown(rt);
        return NULL;
    }
    return rt;
}

static GeasContract* sign(GeasRuntime* rt, const char* name) {
    GeasContract* c = NULL;
    GeasStatus st = geas_contract_sign(rt, name, NULL, 0, 0, &c);
    CHECK(st == GEAS_OK && c, name);
    return st == GEAS_OK ? c : NULL;
}

/* One run(job) answered, rendered against want */
static void expect_run(GeasContract* c, const char* pledge, int64_t job, const char* want) {
    GeasValue arg = int_val(job);
    GeasValue out;
    GeasStatus st = geas_pledge_fulfill_sync(c, pledge, &arg, 1, NULL, 0, &out);
    CHECK(st == GEAS_OK, pledge);
    if (st == GEAS_OK) CHECK(renders_as(&out, want), pledge);
}

/* ---- the cases ---- */

/* Every step through its value, fetch Busy twice and tried again on its term */
static void test_forward(void) {
    steps_reset();
    GeasRuntime* rt = dispatch_runtime();
    if (!rt) return;
    GeasContract* c = sign(rt, "Relay");
    if (c) {
        atomic_store(&g_fetch.busy_left, 2);
        expect_run(c, "forward", 5, "Ok(15)");
        CHECK(atomic_load(&g_fetch.attempts) == 3, "fetch ran on its retry term");
        CHECK(atomic_load(&g_shape.attempts) == 1, "shape ran once");
        CHECK(atomic_load(&g_store.attempts) == 1, "store ran once");
        pthread_mutex_lock(&g_sleep_mu);
        int delays = g_nsleeps == 2 && g_sleeps[0] == STEP_DELAY_MS && g_sleeps[1] == STEP_DELAY_MS;
        pthread_mutex_unlock(&g_sleep_mu);
        CHECK(delays, "the retry waited the term's delay twice");
        CHECK(item_is(c, "forward", GEAS_ITEM_FULFILLED), "forward latched");
        CHECK(geas_contract_break(c) == GEAS_OK, "break the relay");
    }
    geas_runtime_shutdown(rt);
}

/* The latches the values made land on the Dispatch they are bound to */
static void test_settle(void) {
    steps_reset();
    GeasRuntime* rt = dispatch_runtime();
    if (!rt) return;
    GeasContract* c = sign(rt, "Relay");
    if (c) {
        expect_run(c, "settle", 1, "Ok((\"landed\", []))");
        atomic_store(&g_store.busy_left, 5);
        expect_run(c, "settle", 1, "Ok((\"stopped\", [\"store\"]))");
        CHECK(atomic_load(&g_store.attempts) == 3, "store ran once, then once and once again");
        CHECK(geas_contract_break(c) == GEAS_OK, "break the relay");
    }
    geas_runtime_shutdown(rt);
}

/* store stays Busy past its one retry: it latches Broken and forward answers Err(Busy), variant 0 */
static void test_exhausted(void) {
    steps_reset();
    GeasRuntime* rt = dispatch_runtime();
    if (!rt) return;
    GeasContract* c = sign(rt, "Relay");
    if (c) {
        atomic_store(&g_store.busy_left, 5);
        expect_run(c, "forward", 1, "Err(#0)");
        CHECK(atomic_load(&g_store.attempts) == 2, "store ran once and once again");
        CHECK(atomic_load(&g_fetch.attempts) == 1, "fetch ran before it");
        CHECK(item_is(c, "forward", GEAS_ITEM_BROKEN), "forward latched broken on the Err");
        CHECK(geas_contract_break(c) == GEAS_OK, "break the relay");
    }
    geas_runtime_shutdown(rt);
}

/* The latch forward made rides the row and comes back whole */
static void test_park(const char* dsn) {
    steps_reset();
    GeasRuntime* rt = dispatch_runtime();
    if (!rt) return;
    GeasContract* c = sign(rt, "Relay");
    if (c) {
        expect_run(c, "forward", 2, "Ok(9)");
        CHECK(geas_instance_park(c, dsn, "relay") == GEAS_OK, "park the relay");
        CHECK(geas_contract_release(c) == GEAS_OK, "release the parked relay");
        CHECK(geas_contract_free(c) == GEAS_OK, "free the released handle");
    }
    geas_runtime_shutdown(rt);
    GeasRuntime* rt2 = dispatch_runtime();
    if (!rt2) return;
    GeasContract* back = NULL;
    CHECK(geas_instance_claim(rt2, dsn, "relay", 0, &back) == GEAS_OK && back,
          "claim the relay in a fresh runtime");
    if (back) {
        CHECK(item_is(back, "forward", GEAS_ITEM_FULFILLED), "the forward latch came back");
        expect_run(back, "settle", 2, "Ok((\"landed\", []))");
        CHECK(geas_contract_state(back) == GEAS_FULFILLED, "the claimed relay is fulfilled");
        CHECK(geas_contract_break(back) == GEAS_OK, "break the claimed relay");
    }
    geas_runtime_shutdown(rt2);
}

/* ---- the hammer ---- */

typedef struct Hammer {
    GeasRuntime* rt;
    GeasContract* c;
    int failures;
} Hammer;

static int forward_once(GeasContract* c, int64_t job) {
    GeasValue arg = int_val(job);
    GeasValue out;
    GeasStatus st = geas_pledge_fulfill_sync(c, "forward", &arg, 1, NULL, 0, &out);
    if (st != GEAS_OK || out.ty != GEAS_TY_RESULT || out.tag != 0 || !out.as.box) return 0;
    return ((const GeasValue*)out.as.box)->as.i == (job + 1) * 2 + 3;
}

/* Many threads on one Relay, each forward walking a Dispatch of its own */
static void* shared_runs(void* arg) {
    Hammer* h = (Hammer*)arg;
    for (int i = 0; i < HAMMER_RUNS; i++) {
        if (!forward_once(h->c, i)) h->failures++;
    }
    return NULL;
}

/* A Relay per run per thread, signed, walked, and broken */
static void* own_runs(void* arg) {
    Hammer* h = (Hammer*)arg;
    for (int i = 0; i < HAMMER_RUNS / 4; i++) {
        GeasContract* c = NULL;
        if (geas_contract_sign(h->rt, "Relay", NULL, 0, 0, &c) != GEAS_OK) {
            h->failures++;
            continue;
        }
        if (!forward_once(c, i)) h->failures++;
        if (geas_contract_break(c) != GEAS_OK) h->failures++;
    }
    return NULL;
}

static void run_threads(void* (*fn)(void*), Hammer* hs) {
    pthread_t threads[HAMMER_THREADS];
    for (int i = 0; i < HAMMER_THREADS; i++) pthread_create(&threads[i], NULL, fn, &hs[i]);
    for (int i = 0; i < HAMMER_THREADS; i++) pthread_join(threads[i], NULL);
}

static void test_threads(void) {
    steps_reset();
    GeasRuntime* rt = dispatch_runtime();
    if (!rt) return;
    GeasContract* c = sign(rt, "Relay");
    Hammer hs[HAMMER_THREADS];
    for (int i = 0; c && i < HAMMER_THREADS; i++) hs[i] = (Hammer){ rt, c, 0 };
    if (c) run_threads(shared_runs, hs);
    for (int i = 0; c && i < HAMMER_THREADS; i++) CHECK(hs[i].failures == 0, "one relay, many threads");
    if (c) {
        int runs = HAMMER_THREADS * HAMMER_RUNS;
        CHECK(atomic_load(&g_shape.attempts) == runs, "every forward reached shape once");
        CHECK(item_is(c, "forward", GEAS_ITEM_FULFILLED), "the hammered relay latched forward");
        CHECK(geas_contract_break(c) == GEAS_OK, "break the hammered relay");
    }
    for (int i = 0; i < HAMMER_THREADS; i++) hs[i] = (Hammer){ rt, NULL, 0 };
    run_threads(own_runs, hs);
    for (int i = 0; i < HAMMER_THREADS; i++) CHECK(hs[i].failures == 0, "a relay per thread");
    geas_runtime_shutdown(rt);
}

int main(void) {
    char stem[64];
    char dsn[96];
    snprintf(stem, sizeof(stem), "geas_dispatch_%ld", (long)getpid());
    if (!fresh_dsn(dsn, sizeof(dsn), stem)) {
        fprintf(stderr, "[%s] FAIL: mkstemp\n", TEST_NAME);
        return 1;
    }
    test_forward();
    test_settle();
    test_exhausted();
    test_park(dsn);
    test_threads();
    unlink(dsn);
    if (atomic_load(&g_failures)) return 1;
    printf("[%s] ok\n", TEST_NAME);
    return 0;
}
