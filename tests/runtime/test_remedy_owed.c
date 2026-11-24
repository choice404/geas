/* test_remedy_owed.c: the remedy gate across a park. A remedy a park row
 * caught in flight, inside its body or resting in a retry delay, is owed on
 * the resumed instance and the pass runs it again from its first attempt,
 * while a remedy that finished, or failed with its retries spent, keeps its
 * outcome and never runs again. Each case is resumed on one runtime and
 * claimed on another. An explicit break with an armed autopark writes the
 * row it leaves behind, so a Broken instance resumes and claims with its
 * state, latches, Err payloads, and remedy outcomes readable and every
 * fulfillment and signal refused. */
#define TEST_NAME "test_remedy_owed"
#include "workflow_util.h"

#include <unistd.h>

/* ---- what the bodies do ---- */

enum { PARK_NONE, PARK_IN_UNPAY, PARK_IN_DELAY, PARK_IN_UNBOOK };

static const char* g_dsn;
static GeasContract* g_target;
static atomic_int g_park_mode;
static atomic_int g_park_status;
static atomic_int g_unbook_calls;
static atomic_int g_unpay_calls;
static atomic_int g_unseat_calls;
static atomic_int g_unpay_failures;
static atomic_int g_unseat_fails;
static atomic_llong g_unpay_arg;

static void calls_reset(void) {
    atomic_store(&g_unbook_calls, 0);
    atomic_store(&g_unpay_calls, 0);
    atomic_store(&g_unseat_calls, 0);
    atomic_store(&g_unpay_arg, 0);
    sleeps_reset();
}

/* Parks the instance under both keys, the one a resume reads and the one a
 * claim takes, once per armed mode */
static void park_both(GeasContract* c, int mode) {
    int expected = mode;
    if (!atomic_compare_exchange_strong(&g_park_mode, &expected, PARK_NONE)) return;
    GeasStatus st = geas_instance_park(c, g_dsn, "resume");
    if (st == GEAS_OK) st = geas_instance_park(c, g_dsn, "claim");
    atomic_store(&g_park_status, (int)st);
}

static void park_in_delay(void) {
    if (g_target) park_both(g_target, PARK_IN_DELAY);
}

static GeasStatus body_ok(GeasContract* c, int64_t v, GeasValue* out) {
    return ok_int(c, v, out);
}

static GeasStatus fn_book(void* ctx, const GeasValue* a, size_t n, GeasValue* out) {
    (void)a; (void)n;
    return body_ok(ctx, 11, out);
}

static GeasStatus fn_pay(void* ctx, const GeasValue* a, size_t n, GeasValue* out) {
    (void)a; (void)n;
    return body_ok(ctx, 22, out);
}

static GeasStatus fn_seat(void* ctx, const GeasValue* a, size_t n, GeasValue* out) {
    (void)a; (void)n;
    return body_ok(ctx, 33, out);
}

static GeasStatus fn_fail(void* ctx, const GeasValue* a, size_t n, GeasValue* out) {
    (void)a; (void)n;
    return err_variant(ctx, 0, out);
}

static GeasStatus fn_miss(void* ctx, const GeasValue* a, size_t n, GeasValue* out) {
    (void)a; (void)n;
    return err_variant(ctx, 2, out);
}

static GeasStatus fn_unbook(void* ctx, const GeasValue* a, size_t n, GeasValue* out) {
    (void)a; (void)n;
    atomic_fetch_add(&g_unbook_calls, 1);
    park_both(ctx, PARK_IN_UNBOOK);
    memset(out, 0, sizeof(*out));
    return GEAS_OK;
}

/* unpay fails by status while its failure budget lasts, a lifecycle failure
 * its retry term takes */
static GeasStatus fn_unpay(void* ctx, const GeasValue* a, size_t n, GeasValue* out) {
    atomic_fetch_add(&g_unpay_calls, 1);
    if (n == 1) atomic_store(&g_unpay_arg, a[0].as.i);
    park_both(ctx, PARK_IN_UNPAY);
    memset(out, 0, sizeof(*out));
    if (atomic_load(&g_unpay_failures) > 0) {
        atomic_fetch_sub(&g_unpay_failures, 1);
        return GEAS_ERR_STORE;
    }
    return GEAS_OK;
}

static GeasStatus fn_unseat(void* ctx, const GeasValue* a, size_t n, GeasValue* out) {
    (void)a; (void)n;
    atomic_fetch_add(&g_unseat_calls, 1);
    if (atomic_load(&g_unseat_fails)) return err_variant(ctx, 4, out);
    memset(out, 0, sizeof(*out));
    return GEAS_OK;
}

/* ---- the Owed contract ----
 * fulfill: book && pay && seat && ping; break: fail. miss latches an Err the policy
 * never reads, and ping is a loose signal. The pass runs unseat, unpay,
 * unbook, newest latch first */

enum { P_BOOK = 0, P_PAY, P_SEAT, P_FAIL, P_MISS, P_PING };

static const GeasPledgeDesc k_pledges[] = {
    { "book", NULL, 0, fn_book, -1 }, { "pay", NULL, 0, fn_pay, -1 },
    { "seat", NULL, 0, fn_seat, -1 }, { "fail", NULL, 0, fn_fail, -1 },
    { "miss", NULL, 0, fn_miss, -1 }, { "ping", NULL, 0, NULL, -1 },
};
static const uint8_t k_kinds[] = {
    GEAS_KIND_PLEDGE, GEAS_KIND_PLEDGE, GEAS_KIND_PLEDGE,
    GEAS_KIND_PLEDGE, GEAS_KIND_PLEDGE, GEAS_KIND_SIGNAL,
};
static const GeasReqAtom k_atoms[] = {
    { "book", GEAS_ATOM_FULFILLED, -1, P_BOOK },
    { "pay",  GEAS_ATOM_FULFILLED, -1, P_PAY },
    { "seat", GEAS_ATOM_FULFILLED, -1, P_SEAT },
    { "fail", GEAS_ATOM_BROKEN,    -1, P_FAIL },
    { "ping", GEAS_ATOM_FULFILLED, -1, P_PING },
};
static const GeasReqOp k_fulfill[] = {
    { GEAS_REQ_ATOM, 0 }, { GEAS_REQ_ATOM, 1 }, { GEAS_REQ_AND, 0 },
    { GEAS_REQ_ATOM, 2 }, { GEAS_REQ_AND, 0 }, { GEAS_REQ_ATOM, 4 }, { GEAS_REQ_AND, 0 },
};
static const GeasReqOp k_break[] = { { GEAS_REQ_ATOM, 3 } };
static const GeasRemedyDesc k_remedies[] = {
    { "unbook", NULL, P_BOOK, 0, fn_unbook, { 0 } },
    { "unpay",  NULL, P_PAY,  1, fn_unpay,  { .retry_count = 1, .retry_every_ms = 20 } },
    { "unseat", NULL, P_SEAT, 0, fn_unseat, { 0 } },
};
static const GeasContractDesc k_owed = {
    .name = "Owed", .shape_hash = 0xc301ULL, .version = 1,
    .npledges = 6, .pledges = k_pledges,
    .natoms = 5, .atoms = k_atoms, .has_reqs = 1,
    .nfulfill = 7, .req_fulfill = k_fulfill, .nbreak = 1, .req_break = k_break,
    .pledge_kinds = k_kinds, .nremedies = 3, .remedies = k_remedies,
};

static GeasRuntime* owed_runtime(void) {
    GeasRuntime* rt = fake_runtime();
    CHECK(rt != NULL, "runtime starts");
    if (!rt) return NULL;
    CHECK(geas_register_contract(rt, &k_owed) == GEAS_OK, "register Owed");
    return rt;
}

static GeasContract* sign_landed(GeasRuntime* rt) {
    GeasContract* c = NULL;
    CHECK(geas_contract_sign(rt, "Owed", NULL, 0, 0, &c) == GEAS_OK, "sign Owed");
    if (!c) return NULL;
    CHECK(run(c, "book", NULL, 0, NULL) == GEAS_OK, "book lands");
    CHECK(run(c, "pay", NULL, 0, NULL) == GEAS_OK, "pay lands");
    CHECK(run(c, "seat", NULL, 0, NULL) == GEAS_OK, "seat lands");
    return c;
}

static int remedy_is(GeasContract* c, const char* name, GeasRemedyState s) {
    return geas_remedy_state(c, name) == s;
}

/* Resumes or claims the row under key on a fresh runtime */
static GeasContract* bring_back(GeasRuntime* rt, const char* key, int is_claim) {
    GeasContract* c = NULL;
    GeasStatus st = is_claim ? geas_instance_claim(rt, g_dsn, key, 0, &c)
                             : geas_instance_resume(rt, g_dsn, key, 0, &c);
    CHECK(st == GEAS_OK, is_claim ? "the row claims" : "the row resumes");
    return c;
}

/* Breaks the contract through its break line with the park armed, and
 * checks the live pass ran to its end */
static void break_parked(GeasRuntime* rt, int mode) {
    atomic_store(&g_park_status, -1);
    atomic_store(&g_park_mode, mode);
    GeasContract* c = sign_landed(rt);
    if (!c) return;
    g_target = c;
    CHECK(run(c, "fail", NULL, 0, NULL) == GEAS_OK, "fail answers its Err");
    g_target = NULL;
    CHECK(atomic_load(&g_park_status) == GEAS_OK, "the pass parked under both keys");
    CHECK(geas_contract_state(c) == GEAS_BROKEN, "the live pass ends Broken");
}

/* ---- a remedy parked inside its body ---- */

static void check_in_body(GeasContract* r) {
    CHECK(remedy_is(r, "unpay", GEAS_REMEDY_DONE), "the first tick finished the pass");
    CHECK(geas_contract_state(r) == GEAS_BROKEN, "and latched Broken");
    CHECK(atomic_load(&g_unpay_calls) == 1, "the remedy in flight ran once more");
    CHECK(atomic_load(&g_unpay_arg) == 22, "handed the Ok value the row kept");
    CHECK(atomic_load(&g_unbook_calls) == 1, "the remedy not started ran once");
    CHECK(atomic_load(&g_unseat_calls) == 0, "the remedy that finished never ran again");
    CHECK(remedy_is(r, "unseat", GEAS_REMEDY_DONE) && remedy_is(r, "unbook", GEAS_REMEDY_DONE),
          "every remedy reads done");
    CHECK(geas_partial_remedy_count(r) == 0, "no failure on the surface");
}

static void test_in_body(void) {
    calls_reset();
    clock_set(1000);
    GeasRuntime* a = owed_runtime();
    if (!a) return;
    break_parked(a, PARK_IN_UNPAY);
    CHECK(atomic_load(&g_unpay_calls) == 1 && atomic_load(&g_unbook_calls) == 1 &&
          atomic_load(&g_unseat_calls) == 1, "each remedy ran once live");
    geas_runtime_shutdown(a);
    for (int is_claim = 0; is_claim < 2; is_claim++) {
        calls_reset();
        GeasRuntime* b = owed_runtime();
        if (!b) return;
        GeasContract* r = bring_back(b, is_claim ? "claim" : "resume", is_claim);
        if (r) check_in_body(r);
        geas_runtime_shutdown(b);
    }
}

/* ---- a remedy parked in its retry delay ---- */

/* The row carries no remedy attempt count, so the retry budget starts again:
 * one failure and the retry the term grants finish it, where a budget
 * carried across would have failed it */
static void check_in_delay(GeasContract* r) {
    atomic_store(&g_unpay_failures, 1);
    CHECK(geas_instance_tick(r) == GEAS_OK, "the first tick runs the pass");
    CHECK(geas_contract_state(r) == GEAS_BROKEN, "the pass ends Broken");
    CHECK(atomic_load(&g_unpay_calls) == 2, "the waiting remedy runs from its first attempt");
    CHECK(remedy_is(r, "unpay", GEAS_REMEDY_DONE), "and its retry finishes it");
    CHECK(g_nsleeps == 1 && g_sleeps[0] == 20, "one retry delay, the term's first");
    CHECK(atomic_load(&g_unbook_calls) == 1, "the remedy not started ran once");
    CHECK(atomic_load(&g_unseat_calls) == 0, "the remedy that finished never ran again");
    CHECK(geas_partial_remedy_count(r) == 0, "no failure on the surface");
}

static void test_in_delay(void) {
    calls_reset();
    clock_set(1000);
    GeasRuntime* a = owed_runtime();
    if (!a) return;
    atomic_store(&g_unpay_failures, 1);
    g_sleep_hook = park_in_delay;
    break_parked(a, PARK_IN_DELAY);
    g_sleep_hook = NULL;
    CHECK(atomic_load(&g_unpay_calls) == 2, "unpay failed once live and its retry finished it");
    geas_runtime_shutdown(a);
    for (int is_claim = 0; is_claim < 2; is_claim++) {
        calls_reset();
        GeasRuntime* b = owed_runtime();
        if (!b) return;
        GeasContract* r = bring_back(b, is_claim ? "claim" : "resume", is_claim);
        if (r) check_in_delay(r);
        geas_runtime_shutdown(b);
    }
    atomic_store(&g_unpay_failures, 0);
}

/* ---- outcomes that stand ---- */

/* unseat failed by Err and unpay spent its retry before unbook parked the
 * pass from its body: both keep their outcomes, and only unbook runs again */
static void check_spent(GeasContract* r) {
    CHECK(geas_instance_tick(r) == GEAS_OK, "the first tick runs the pass");
    CHECK(geas_contract_state(r) == GEAS_BROKEN, "the pass ends Broken");
    CHECK(atomic_load(&g_unbook_calls) == 1, "the remedy in flight ran once more");
    CHECK(atomic_load(&g_unpay_calls) == 0, "the spent remedy never ran again");
    CHECK(atomic_load(&g_unseat_calls) == 0, "nor the one that failed by Err");
    CHECK(remedy_is(r, "unpay", GEAS_REMEDY_FAILED) && remedy_is(r, "unseat", GEAS_REMEDY_FAILED),
          "both read failed");
    CHECK(geas_partial_remedy_count(r) == 2, "two failures on the surface");
    CHECK(geas_partial_remedy_status(r, 0) == GEAS_ERR_STORE, "unpay keeps its status");
    const GeasValue* err = NULL;
    CHECK(geas_partial_remedy_status(r, 1) == GEAS_OK &&
          geas_partial_remedy_error(r, 1, &err) == GEAS_OK && err &&
          err->ty == GEAS_TY_SUM && err->tag == 4, "unseat keeps its Err payload");
}

static void test_spent(void) {
    calls_reset();
    clock_set(1000);
    GeasRuntime* a = owed_runtime();
    if (!a) return;
    atomic_store(&g_unpay_failures, 2);
    atomic_store(&g_unseat_fails, 1);
    break_parked(a, PARK_IN_UNBOOK);
    CHECK(atomic_load(&g_unpay_calls) == 2, "unpay spent its one retry live");
    geas_runtime_shutdown(a);
    for (int is_claim = 0; is_claim < 2; is_claim++) {
        calls_reset();
        GeasRuntime* b = owed_runtime();
        if (!b) return;
        GeasContract* r = bring_back(b, is_claim ? "claim" : "resume", is_claim);
        if (r) check_spent(r);
        geas_runtime_shutdown(b);
    }
    atomic_store(&g_unpay_failures, 0);
    atomic_store(&g_unseat_fails, 0);
}

/* ---- the row an explicit break leaves ---- */

/* What a Broken row reads on any runtime: the state, the latches, miss's
 * Err payload, the remedy outcomes, and a refusal for every move */
static void check_broken(GeasContract* r, int has_pass) {
    calls_reset();
    CHECK(geas_contract_state(r) == GEAS_BROKEN, "the row reads Broken");
    CHECK(item_is(r, "book", GEAS_ITEM_FULFILLED) && item_is(r, "seat", GEAS_ITEM_FULFILLED),
          "the latches crossed");
    CHECK(item_is(r, "miss", GEAS_ITEM_BROKEN), "and the broken one");
    const char* name = NULL;
    const GeasValue* err = NULL;
    CHECK(geas_partial_error(r, 0, &name, &err) == GEAS_OK && name &&
          strcmp(name, "miss") == 0 && err && err->ty == GEAS_TY_SUM && err->tag == 2,
          "miss's Err payload crossed");
    GeasRemedyState done = has_pass ? GEAS_REMEDY_DONE : GEAS_REMEDY_IDLE;
    GeasRemedyState failed = has_pass ? GEAS_REMEDY_FAILED : GEAS_REMEDY_IDLE;
    CHECK(remedy_is(r, "unbook", done) && remedy_is(r, "unpay", done),
          "the remedies that ran read done");
    CHECK(remedy_is(r, "unseat", failed), "the one that failed reads failed");
    CHECK(geas_partial_remedy_count(r) == (size_t)(has_pass ? 1 : 0), "its failure is listed");
    if (has_pass) {
        err = NULL;
        CHECK(geas_partial_remedy_error(r, 0, &err) == GEAS_OK && err &&
              err->ty == GEAS_TY_SUM && err->tag == 4, "with its Err payload");
    }
    CHECK(run(r, "pay", NULL, 0, NULL) == GEAS_ERR_STATE, "a fulfillment is refused");
    CHECK(geas_signal(r, "ping", NULL, 0) == GEAS_ERR_STATE, "a signal is refused");
    CHECK(geas_instance_tick(r) == GEAS_OK, "a tick");
    CHECK(atomic_load(&g_unbook_calls) + atomic_load(&g_unpay_calls) +
          atomic_load(&g_unseat_calls) == 0, "runs no remedy");
    CHECK(geas_contract_break(r) == GEAS_OK, "the resumed record breaks");
    CHECK(geas_contract_free(r) == GEAS_OK, "and frees");
}

/* Signs and fulfills, arms the autopark under key when one is given, and
 * breaks */
static void break_armed(GeasRuntime* rt, const char* key) {
    GeasContract* c = sign_landed(rt);
    if (!c) return;
    CHECK(run(c, "miss", NULL, 0, NULL) == GEAS_OK, "miss answers its Err");
    CHECK(geas_signal(c, "ping", NULL, 0) == GEAS_OK, "ping lands");
    CHECK(geas_contract_state(c) == GEAS_FULFILLED, "every atom of the fulfill line landed");
    if (key) CHECK(geas_contract_set_autopark(c, g_dsn, key) == GEAS_OK, "arm the autopark");
    atomic_store(&g_unseat_fails, 1);
    CHECK(geas_contract_break(c) == GEAS_OK, "the explicit break");
    atomic_store(&g_unseat_fails, 0);
    CHECK(geas_contract_state(c) == GEAS_BROKEN, "the instance reads Broken");
    CHECK(geas_instance_park(c, g_dsn, "late") == GEAS_ERR_STATE,
          "a reclaimed instance still refuses a park of its own");
    CHECK(geas_contract_free(c) == GEAS_OK, "and frees");
}

static void test_broken_row(void) {
    calls_reset();
    clock_set(1000);
    GeasRuntime* a = owed_runtime();
    if (!a) return;
    /* A Fulfilled contract runs no remedy on its break, and its row still
     * reads Broken, the state the break leaves */
    break_armed(a, "fulfilled");
    CHECK(atomic_load(&g_unbook_calls) + atomic_load(&g_unpay_calls) +
          atomic_load(&g_unseat_calls) == 0, "a fulfilled contract undoes nothing");
    break_armed(a, NULL);
    geas_runtime_shutdown(a);

    GeasRuntime* b = owed_runtime();
    if (!b) return;
    GeasContract* r = bring_back(b, "fulfilled", 0);
    if (r) check_broken(r, 0);
    r = bring_back(b, "fulfilled", 1);
    if (r) check_broken(r, 0);
    GeasContract* gone = NULL;
    CHECK(geas_instance_resume(b, g_dsn, "fulfilled", 0, &gone) == GEAS_ERR_NAME,
          "the claim took the row");
    geas_runtime_shutdown(b);
}

/* A contract broken while Signed runs its pass, and the row the break
 * writes carries every remedy outcome */
static GeasContract* sign_partial(GeasRuntime* rt) {
    GeasContract* c = NULL;
    CHECK(geas_contract_sign(rt, "Owed", NULL, 0, 0, &c) == GEAS_OK, "sign Owed");
    if (!c) return NULL;
    CHECK(run(c, "book", NULL, 0, NULL) == GEAS_OK, "book lands");
    CHECK(run(c, "pay", NULL, 0, NULL) == GEAS_OK, "pay lands");
    CHECK(run(c, "miss", NULL, 0, NULL) == GEAS_OK, "miss answers its Err");
    CHECK(run(c, "seat", NULL, 0, NULL) == GEAS_OK, "seat lands");
    return c;
}

static void test_broken_pass(void) {
    calls_reset();
    clock_set(1000);
    GeasRuntime* a = owed_runtime();
    if (!a) return;
    GeasContract* c = sign_partial(a);
    if (!c) return;
    CHECK(geas_contract_set_autopark(c, g_dsn, "broken") == GEAS_OK, "arm the autopark");
    atomic_store(&g_unseat_fails, 1);
    CHECK(geas_contract_break(c) == GEAS_OK, "the explicit break");
    atomic_store(&g_unseat_fails, 0);
    CHECK(atomic_load(&g_unbook_calls) == 1 && atomic_load(&g_unpay_calls) == 1 &&
          atomic_load(&g_unseat_calls) == 1, "the break ran every remedy once");
    CHECK(geas_contract_free(c) == GEAS_OK, "free");
    geas_runtime_shutdown(a);

    GeasRuntime* b = owed_runtime();
    if (!b) return;
    GeasContract* r = bring_back(b, "broken", 0);
    if (r) check_broken(r, 1);
    r = bring_back(b, "broken", 1);
    if (r) check_broken(r, 1);
    geas_runtime_shutdown(b);
}

/* A break with no autopark armed writes nothing */
static void test_unarmed(void) {
    GeasRuntime* a = owed_runtime();
    if (!a) return;
    GeasContract* c = sign_partial(a);
    if (c) {
        CHECK(geas_contract_break(c) == GEAS_OK, "break unarmed");
        CHECK(geas_contract_free(c) == GEAS_OK, "free");
    }
    GeasContract* r = NULL;
    CHECK(geas_instance_resume(a, g_dsn, "unarmed", 0, &r) == GEAS_ERR_NAME, "no row");
    geas_runtime_shutdown(a);
}

int main(void) {
    alarm(60);
    char path[] = "/tmp/geas_remedy_owed_XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0, "create the park database");
    if (fd < 0) return 1;
    close(fd);
    g_dsn = path;
    test_in_body();
    test_in_delay();
    test_spent();
    test_broken_row();
    test_broken_pass();
    test_unarmed();
    unlink(path);
    int failures = atomic_load(&g_failures);
    if (failures) {
        fprintf(stderr, "[%s] %d failures\n", TEST_NAME, failures);
        return 1;
    }
    printf("[%s] ok\n", TEST_NAME);
    return 0;
}
