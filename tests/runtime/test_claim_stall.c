/* test_claim_stall.c: a claimed instance answers every host call in time.
 * Runtime A leaves an instance in each state a drain meets: a body still
 * running when the release is asked for, a body just finished, a retry wait
 * a release cuts, a cancel request with nothing in flight, an autopark armed
 * across several latches, and a remedy pass parked while it rests in its
 * retry delay. Runtime B, its ticker running, claims each row, and at once
 * several threads read the state, the partial surface, the vows, and the
 * remedies, tick, and fulfill, while the claiming thread reads the vows the
 * way a bridge reads the signature, and the event hook reads the instance
 * during every delivery. Every call runs under a watchdog: one that does not
 * answer within the limit fails the gate naming the call, the round, and the
 * state A left. Real clock on both runtimes. Every fourth round parks into
 * SQLite and the rest into the memory backend, so a round costs no fsync.
 * Runs under ASan, LSan, and UBSan, and under TSan.
 *
 *   test_claim_stall [rounds] */

#define TEST_NAME "test_claim_stall"
#include "workflow_util.h"
#include "store_memory.h"

#include <sched.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>

/* Rounds a plain run makes, one fresh row each */
#define DEFAULT_ROUNDS 150

/* How long one host call may take before the watchdog calls it lost; far
 * past what any call here takes, even under TSan */
#define CALL_LIMIT_MS 15000

/* Threads on B that hammer the claimed instance beside the claimer */
#define READERS 4

/* Calls each reader makes per round */
#define READER_CALLS 16

/* One slot per thread that makes watched calls: the main thread, the
 * breaker on A, the event hook of each runtime, and the readers */
#define MAX_SLOTS (READERS + 4)

/* ---- the watchdog ---- */

typedef struct Watch {
    atomic_llong since_ms;   /* 0 while no call is in flight */
    const char* _Atomic what;
} Watch;

static Watch g_watch[MAX_SLOTS];
static atomic_int g_round;
static const char* _Atomic g_mode;
static atomic_int g_is_done;

static int64_t real_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void watch_begin(int slot, const char* what) {
    atomic_store(&g_watch[slot].what, what);
    atomic_store(&g_watch[slot].since_ms, (long long)real_ms());
}

static void watch_end(int slot) {
    atomic_store(&g_watch[slot].since_ms, 0);
}

/* A watched call: the statement runs with its slot marked */
#define WATCHED(slot, what, stmt)        \
    do {                                 \
        watch_begin((slot), (what));     \
        stmt;                            \
        watch_end(slot);                 \
    } while (0)

static void* watchdog_main(void* arg) {
    (void)arg;
    while (!atomic_load(&g_is_done)) {
        int64_t now = real_ms();
        for (int s = 0; s < MAX_SLOTS; s++) {
            long long since = atomic_load(&g_watch[s].since_ms);
            if (since == 0 || now - since < CALL_LIMIT_MS) continue;
            fprintf(stderr, "[%s] FAIL: %s on slot %d did not answer within %d ms, "
                    "round %d, A left the row %s\n", TEST_NAME,
                    atomic_load(&g_watch[s].what), s, CALL_LIMIT_MS,
                    atomic_load(&g_round), atomic_load(&g_mode));
            fflush(stderr);
            _exit(1);
        }
        usleep(50 * 1000);
    }
    return NULL;
}

/* Slots by role */
enum { SLOT_MAIN = 0, SLOT_BREAKER = 1, SLOT_HOOK_A = 2, SLOT_HOOK_B = 3, SLOT_READER = 4 };

/* ---- the bodies ---- */

static atomic_int g_slow_started;
static atomic_int g_flaky_started;
static atomic_int g_unseal_started;

static GeasStatus body_open(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    (void)nargs;
    return ok_int(ctx, 1, out);
}

/* Runs up to a few milliseconds, returning early on any cancel */
static GeasStatus body_slow(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    (void)nargs;
    atomic_store(&g_slow_started, 1);
    int64_t until = real_ms() + 1 + (atomic_load(&g_round) % 4);
    while (real_ms() < until && !geas_cancel_requested(ctx)) sched_yield();
    return ok_int(ctx, 2, out);
}

/* A lifecycle failure every time, so its retry term waits with the lock out */
static GeasStatus body_flaky(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)ctx;
    (void)args;
    (void)nargs;
    (void)out;
    atomic_store(&g_flaky_started, 1);
    return GEAS_ERR_STORE;
}

static GeasStatus body_seal(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    (void)nargs;
    return ok_int(ctx, 3, out);
}

static GeasStatus body_undo(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)ctx;
    (void)args;
    (void)nargs;
    memset(out, 0, sizeof(*out));
    return GEAS_OK;
}

/* Fails every attempt, so the pass rests in the retry delay before undo */
static GeasStatus body_unseal(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)ctx;
    (void)args;
    (void)nargs;
    (void)out;
    atomic_store(&g_unseal_started, 1);
    return GEAS_ERR_STORE;
}

/* ---- the contract ---- */

enum { P_OPEN = 0, P_SLOW = 1, P_FLAKY = 2, P_SEAL = 3, NPLEDGES = 4 };

static const char* const PLEDGE_NAMES[NPLEDGES] = { "open", "slow", "flaky", "seal" };

static const GeasVowDesc stall_vows[] = {
    { .name = "ledger", .ty = GEAS_TY_STRING, .has_default = 1,
      .default_value = { .ty = GEAS_TY_STRING, .as.s = { (uint8_t*)"stall", 5 } } },
};
static const GeasPledgeDesc stall_pledges[] = {
    { "open", NULL, 0, body_open, -1 },
    { "slow", NULL, 0, body_slow, -1 },
    { "flaky", NULL, 0, body_flaky, -1 },
    { "seal", NULL, 0, body_seal, -1 },
};
static const GeasTermDesc stall_terms[] = {
    { 0 }, { 0 }, { .retry_count = 3, .retry_every_ms = 4 }, { 0 },
};
static const GeasRemedyDesc stall_remedies[] = {
    { "undo", NULL, P_OPEN, 1, body_undo, { 0 } },
    { "unseal", NULL, P_SEAL, 1, body_unseal, { .retry_count = 1, .retry_every_ms = 40 } },
};
static const GeasContractDesc stall = {
    .name = "Stall", .version = 1, .shape_hash = 0x57a11,
    .nvows = 1, .vows = stall_vows,
    .npledges = NPLEDGES, .pledges = stall_pledges, .pledge_terms = stall_terms,
    .nremedies = 2, .remedies = stall_remedies,
};

/* ---- the event hook ---- */

static atomic_int g_events;

/* Reads the instance inside its own delivery, which never ticks or waits */
static void on_event(void* user, const GeasEvent* e) {
    int slot = (int)(intptr_t)user;
    atomic_fetch_add(&g_events, 1);
    WATCHED(slot, "geas_contract_state from the hook",
            (void)geas_contract_state(e->instance));
    WATCHED(slot, "geas_partial_count from the hook",
            (void)geas_partial_count(e->instance, GEAS_ITEM_FULFILLED));
}

static MemStore g_mem;

static GeasRuntime* stall_runtime(int hook_slot) {
    GeasRuntimeConfig cfg = { .max_threads = 4 };
    GeasRuntime* rt = NULL;
    CHECK(geas_runtime_init(&cfg, &rt) == GEAS_OK, "runtime");
    if (!rt) return NULL;
    CHECK(geas_register_contract(rt, &stall) == GEAS_OK, "register");
    CHECK(geas_store_register_backend(rt, "mem", &MEMORY_BACKEND, &g_mem) == GEAS_OK,
          "memory backend");
    CHECK(geas_runtime_set_event_hook(rt, on_event, (void*)(intptr_t)hook_slot) == GEAS_OK,
          "event hook");
    CHECK(geas_runtime_start_ticker(rt, 1) == GEAS_OK, "ticker");
    return rt;
}

/* ---- what A leaves behind ---- */

static char g_sqlite_dsn[256];
static const char* g_dsn;

static GeasStatus run_watched(int slot, GeasContract* c, uint32_t pledge) {
    GeasValue out;
    GeasStatus st = GEAS_OK;
    WATCHED(slot, PLEDGE_NAMES[pledge],
                 st = geas_pledge_fulfill_sync(c, PLEDGE_NAMES[pledge], NULL, 0, NULL, 0, &out));
    return st;
}

static void spin_until(atomic_int* flag) {
    int64_t until = real_ms() + CALL_LIMIT_MS;
    while (!atomic_load(flag) && real_ms() < until) sched_yield();
    CHECK(atomic_load(flag), "the body started");
}

static void release_armed(GeasContract* c, const char* key) {
    WATCHED(SLOT_MAIN, "geas_contract_set_autopark on A",
            CHECK(geas_contract_set_autopark(c, g_dsn, key) == GEAS_OK, "arm autopark"));
    WATCHED(SLOT_MAIN, "geas_contract_release on A",
            CHECK(geas_contract_release(c) == GEAS_OK, "release on A"));
}

static void wait_future(GeasFuture* f) {
    GeasValue out;
    GeasStatus st = GEAS_OK;
    WATCHED(SLOT_MAIN, "geas_future_wait on A", st = geas_future_wait(f, &out));
    CHECK(st == GEAS_OK || st == GEAS_ERR_STATE, "the cut fulfillment answers");
    geas_future_release(f);
}

/* A body running while the cancel and the release arrive */
static void leave_body_running(GeasContract* c, const char* key) {
    run_watched(SLOT_MAIN, c, P_OPEN);
    atomic_store(&g_slow_started, 0);
    GeasFuture* f = geas_pledge_fulfill(c, "slow", NULL, 0, NULL, 0);
    CHECK(f != NULL, "slow fulfills");
    if (!f) return;
    /* Every other round the release lands before the worker takes the body */
    if (atomic_load(&g_round) % 2) spin_until(&g_slow_started);
    geas_contract_request_cancel(c);
    release_armed(c, key);
    wait_future(f);
}

static void leave_body_finished(GeasContract* c, const char* key) {
    run_watched(SLOT_MAIN, c, P_OPEN);
    run_watched(SLOT_MAIN, c, P_SLOW);
    release_armed(c, key);
}

/* A retry wait the release cuts */
static void leave_retry_waiting(GeasContract* c, const char* key) {
    run_watched(SLOT_MAIN, c, P_OPEN);
    atomic_store(&g_flaky_started, 0);
    GeasFuture* f = geas_pledge_fulfill(c, "flaky", NULL, 0, NULL, 0);
    CHECK(f != NULL, "flaky fulfills");
    if (!f) return;
    spin_until(&g_flaky_started);
    geas_contract_request_cancel(c);
    release_armed(c, key);
    wait_future(f);
}

static void leave_cancel_asked(GeasContract* c, const char* key) {
    run_watched(SLOT_MAIN, c, P_OPEN);
    geas_contract_request_cancel(c);
    release_armed(c, key);
}

/* Autopark armed first, so every latch writes the row before the release */
static void leave_autoparked(GeasContract* c, const char* key) {
    WATCHED(SLOT_MAIN, "geas_contract_set_autopark on A",
            CHECK(geas_contract_set_autopark(c, g_dsn, key) == GEAS_OK, "arm autopark"));
    run_watched(SLOT_MAIN, c, P_OPEN);
    run_watched(SLOT_MAIN, c, P_SEAL);
    WATCHED(SLOT_MAIN, "geas_contract_release on A",
            CHECK(geas_contract_release(c) == GEAS_OK, "release on A"));
}

static void* breaker_main(void* arg) {
    GeasContract* c = arg;
    WATCHED(SLOT_BREAKER, "geas_contract_break on A", (void)geas_contract_break(c));
    return NULL;
}

/* A break whose pass rests in unseal's retry delay, parked there. A finishes
 * the pass on its own while B resumes the row Remedying */
static void leave_pass_parked(GeasContract* c, const char* key, pthread_t* breaker) {
    run_watched(SLOT_MAIN, c, P_OPEN);
    run_watched(SLOT_MAIN, c, P_SEAL);
    atomic_store(&g_unseal_started, 0);
    pthread_create(breaker, NULL, breaker_main, c);
    spin_until(&g_unseal_started);
    GeasStatus st = GEAS_ERR_STATE;
    int64_t until = real_ms() + CALL_LIMIT_MS;
    /* The park waits for the lock the pass gives up in its delay */
    while (st != GEAS_OK && real_ms() < until) {
        WATCHED(SLOT_MAIN, "geas_instance_park inside the pass",
                     st = geas_instance_park(c, g_dsn, key));
        if (st != GEAS_OK) sched_yield();
    }
    CHECK(st == GEAS_OK, "the pass parks in its retry delay");
}

typedef enum Mode {
    MODE_BODY_RUNNING, MODE_BODY_FINISHED, MODE_RETRY_WAITING, MODE_CANCEL_ASKED,
    MODE_AUTOPARKED, MODE_PASS_PARKED, NMODES
} Mode;

static const char* const MODE_NAMES[NMODES] = {
    "with a body running", "with its body finished", "inside a retry wait",
    "with a cancel asked", "autoparked at every latch", "inside a parked remedy pass",
};

/* ---- what B does with the claim ---- */

typedef struct Reader {
    int slot;
    unsigned seed;
    GeasContract* c;
} Reader;

static void read_partial(int slot, GeasContract* c) {
    static const GeasItemState kinds[] = {
        GEAS_ITEM_PENDING, GEAS_ITEM_FULFILLED, GEAS_ITEM_BROKEN,
    };
    for (size_t k = 0; k < 3; k++) {
        size_t n = 0;
        WATCHED(slot, "geas_partial_count", n = geas_partial_count(c, kinds[k]));
        for (size_t i = 0; i < n; i++) {
            WATCHED(slot, "geas_partial_name", (void)geas_partial_name(c, kinds[k], i));
        }
    }
    size_t nerr = 0;
    WATCHED(slot, "geas_partial_nerrors", nerr = geas_partial_nerrors(c));
    for (size_t i = 0; i < nerr; i++) {
        const char* name = NULL;
        const GeasValue* err = NULL;
        WATCHED(slot, "geas_partial_error", (void)geas_partial_error(c, i, &name, &err));
    }
}

/* One call drawn from everything a host may do with a live handle */
static void reader_call(Reader* r) {
    GeasContract* c = r->c;
    int slot = r->slot;
    switch (rand_r(&r->seed) % 8) {
    case 0:
        WATCHED(slot, "geas_contract_state", (void)geas_contract_state(c));
        break;
    case 1:
        read_partial(slot, c);
        break;
    case 2:
        WATCHED(slot, "geas_vow_ref", (void)geas_vow_ref(c, "ledger"));
        break;
    case 3:
        WATCHED(slot, "geas_remedy_state", (void)geas_remedy_state(c, "undo"));
        break;
    case 4:
        WATCHED(slot, "geas_partial_lapsed", (void)geas_partial_lapsed(c, "slow"));
        break;
    case 5:
        WATCHED(slot, "geas_instance_tick", (void)geas_instance_tick(c));
        break;
    default:
        (void)run_watched(slot, c, (uint32_t)(rand_r(&r->seed) % NPLEDGES));
        break;
    }
}

static void* reader_main(void* arg) {
    Reader* r = arg;
    for (int i = 0; i < READER_CALLS; i++) reader_call(r);
    return NULL;
}

/* Frees a handle once nothing on any thread still uses it */
static void free_when_idle(GeasContract* c, const char* what) {
    GeasStatus st = GEAS_ERR_STATE;
    int64_t until = real_ms() + CALL_LIMIT_MS;
    while (st != GEAS_OK && real_ms() < until) {
        WATCHED(SLOT_MAIN, what, st = geas_contract_free(c));
        if (st != GEAS_OK) sched_yield();
    }
    CHECK(st == GEAS_OK, "the handle frees");
}

/* Ends the claimed instance the ways a bridge ending does: parked and
 * released, released under autopark, or broken */
static void end_claimed(GeasContract* c, const char* key, int round) {
    switch (round % 3) {
    case 0: {
        GeasStatus st = GEAS_OK;
        WATCHED(SLOT_MAIN, "geas_instance_park on B", st = geas_instance_park(c, g_dsn, key));
        CHECK(st == GEAS_OK || st == GEAS_ERR_STATE, "park on B answers");
        WATCHED(SLOT_MAIN, "geas_contract_release on B", (void)geas_contract_release(c));
        break;
    }
    case 1:
        WATCHED(SLOT_MAIN, "geas_contract_set_autopark on B",
                (void)geas_contract_set_autopark(c, g_dsn, key));
        WATCHED(SLOT_MAIN, "geas_contract_release on B", (void)geas_contract_release(c));
        break;
    default:
        WATCHED(SLOT_MAIN, "geas_contract_break on B", (void)geas_contract_break(c));
        break;
    }
    /* A release a running pass refused leaves the instance live: break it */
    GeasContractState state = GEAS_UNSIGNED;
    WATCHED(SLOT_MAIN, "geas_contract_state on B", state = geas_contract_state(c));
    (void)state;
    WATCHED(SLOT_MAIN, "geas_contract_break on B", (void)geas_contract_break(c));
    free_when_idle(c, "geas_contract_free on B");
}

static void claim_and_hammer(GeasRuntime* b, const char* key, int round) {
    GeasContract* c = NULL;
    GeasStatus st = GEAS_OK;
    WATCHED(SLOT_MAIN, "geas_instance_claim on B",
            st = geas_instance_claim(b, g_dsn, key, 0, &c));
    CHECK(st == GEAS_OK && c, "B claims the row");
    if (!c) return;
    pthread_t readers[READERS];
    Reader rs[READERS];
    for (int i = 0; i < READERS; i++) {
        rs[i] = (Reader){ SLOT_READER + i, (unsigned)(round * 131 + i), c };
        pthread_create(&readers[i], NULL, reader_main, &rs[i]);
    }
    /* The claimer reads the signature while the others start */
    WATCHED(SLOT_MAIN, "geas_vow_ref on the claimer", (void)geas_vow_ref(c, "ledger"));
    WATCHED(SLOT_MAIN, "geas_contract_state on the claimer", (void)geas_contract_state(c));
    for (int i = 0; i < READERS; i++) pthread_join(readers[i], NULL);
    end_claimed(c, key, round);
}

/* ---- one round ---- */

static void one_round(GeasRuntime* a, GeasRuntime* b, int round) {
    Mode mode = (Mode)(round % NMODES);
    atomic_store(&g_round, round);
    atomic_store(&g_mode, MODE_NAMES[mode]);
    g_dsn = round % 4 == 0 ? g_sqlite_dsn : "mem:stall";
    char key[32];
    snprintf(key, sizeof(key), "stall-%d", round);
    GeasContract* c = NULL;
    GeasStatus st = GEAS_OK;
    WATCHED(SLOT_MAIN, "geas_contract_sign on A",
            st = geas_contract_sign(a, "Stall", NULL, 0, 0, &c));
    CHECK(st == GEAS_OK && c, "A signs");
    if (!c) return;
    pthread_t breaker;
    int has_breaker = mode == MODE_PASS_PARKED;
    switch (mode) {
    case MODE_BODY_RUNNING: leave_body_running(c, key); break;
    case MODE_BODY_FINISHED: leave_body_finished(c, key); break;
    case MODE_RETRY_WAITING: leave_retry_waiting(c, key); break;
    case MODE_CANCEL_ASKED: leave_cancel_asked(c, key); break;
    case MODE_AUTOPARKED: leave_autoparked(c, key); break;
    default: leave_pass_parked(c, key, &breaker); break;
    }
    claim_and_hammer(b, key, round);
    if (has_breaker) pthread_join(breaker, NULL);
    free_when_idle(c, "geas_contract_free on A");
}

int main(int argc, char** argv) {
    int rounds = argc > 1 ? atoi(argv[1]) : DEFAULT_ROUNDS;
    if (rounds <= 0) rounds = DEFAULT_ROUNDS;
    snprintf(g_sqlite_dsn, sizeof(g_sqlite_dsn), "target/geas-out/test_claim_stall_%d.db",
             (int)getpid());
    unlink(g_sqlite_dsn);
    mem_store_init(&g_mem);
    pthread_t dog;
    pthread_create(&dog, NULL, watchdog_main, NULL);
    GeasRuntime* a = stall_runtime(SLOT_HOOK_A);
    GeasRuntime* b = stall_runtime(SLOT_HOOK_B);
    if (a && b) {
        for (int round = 0; round < rounds; round++) one_round(a, b, round);
    }
    if (a) geas_runtime_shutdown(a);
    if (b) geas_runtime_shutdown(b);
    atomic_store(&g_is_done, 1);
    pthread_join(dog, NULL);
    mem_store_free(&g_mem);
    unlink(g_sqlite_dsn);
    if (atomic_load(&g_failures)) return 1;
    printf("[%s] ok, %d rounds, %d events\n", TEST_NAME, rounds, atomic_load(&g_events));
    return 0;
}
