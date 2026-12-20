/* cross_course: one contract with a course across the two engines. The
 * course waits on a signal, so it parks waiting at step 0. One run signs
 * and parks it; the other, under whichever engine it is handed, resumes
 * the row and then claims it, and each call has to answer the status the
 * run was told to expect and leave the store whole: a resume never takes
 * the row, a refused claim leaves it where it was, and a claim that took
 * it has the claimed instance park it back before it lets go. The clock is
 * fixed, so the row reads the same on every run */
#include "cross.h"
#include "cross_flow.h"

#include <geas/geas.h>

#include <stdio.h>
#include <string.h>

enum { COURSE_WAIT_MS = 10000, SIGNAL_GO = 0 };

static const char* const k_key = "course";

static int64_t fixed_now(void* user) {
    (void)user;
    return 5000;
}

static void fixed_sleep(void* user, uint64_t ms) {
    (void)user;
    (void)ms;
}

/* Waits for the signal at step 0, then ends */
static uint32_t wait_course(void* ctx, GeasCourseFrame* f) {
    uint32_t ready = GEAS_COURSE_WAIT;
    GeasStatus st = geas_course_await(ctx, f, SIGNAL_GO, 0, 0, &ready, &f->slots[0]);
    if (st != GEAS_OK) {
        f->status = st;
        return GEAS_COURSE_STOPPED;
    }
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    f->step = 1;
    return GEAS_COURSE_DONE;
}

static const GeasPledgeDesc k_pledges[] = { { "go", NULL, 0, NULL, -1 } };
static const uint8_t k_kinds[] = { GEAS_KIND_SIGNAL };
static const GeasContractDesc k_desc = {
    .name = "CrossCourse", .version = 1, .shape_hash = 0xC605,
    .npledges = 1, .pledges = k_pledges, .pledge_kinds = k_kinds,
    .course_fn = wait_course, .course_nslots = 1, .course_hash = 0xC606,
};

static GeasRuntime* start(void) {
    GeasRuntimeConfig cfg = { .max_threads = 1 };
    GeasRuntime* rt = NULL;
    if (geas_runtime_init(&cfg, &rt) != GEAS_OK) return NULL;
    GeasStatus clocked = geas_runtime_set_clock(rt, fixed_now, fixed_sleep, NULL);
    GeasStatus registered = geas_register_contract(rt, &k_desc);
    GeasStatus frozen = geas_runtime_freeze(rt);
    printf("course clock %d register %d freeze %d\n", clocked, registered, frozen);
    return rt;
}

/* Where the course stands once it is not running */
static uint32_t settle(GeasContract* c) {
    GeasCourseInfo info = { .size = sizeof(info) };
    GeasStatus st = geas_course_wait(c, COURSE_WAIT_MS, &info);
    printf("course wait %d state %u step %u status %u\n", st, info.state, info.step, info.status);
    return info.state;
}

int cross_course_park(const char* dsn) {
    GeasRuntime* rt = start();
    if (!rt) return 2;
    GeasContract* c = NULL;
    GeasStatus st = geas_contract_sign(rt, k_desc.name, NULL, 0, 0, &c);
    printf("course sign %d\n", st);
    if (st != GEAS_OK) return 1;
    int is_waiting = settle(c) == GEAS_COURSE_WAITING;
    GeasStatus parked = geas_instance_park(c, dsn, k_key);
    GeasStatus released = geas_contract_release(c);
    printf("course park %d release %d free %d\n", parked, released, geas_contract_free(c));
    geas_runtime_shutdown(rt);
    int rows = cross_dump_rows(dsn);
    return is_waiting && parked == GEAS_OK && released == GEAS_OK && rows == 1 ? 0 : 1;
}

/* Lets a handle go with no remedy and no row written */
static void let_go(GeasContract* c) {
    GeasStatus released = geas_contract_release(c);
    printf("course release %d free %d\n", released, geas_contract_free(c));
}

/* The claim took the row: it is gone, and the claimed instance parks it
 * back under the same key before it lets go */
static int claim_took(GeasContract* c, const char* dsn) {
    int is_waiting = settle(c) == GEAS_COURSE_WAITING;
    int is_gone = cross_dump_rows(dsn) == 0;
    GeasStatus parked = geas_instance_park(c, dsn, k_key);
    printf("course park back %d\n", parked);
    let_go(c);
    return is_waiting && is_gone && parked == GEAS_OK;
}

int cross_course_take(const char* dsn, int expect) {
    GeasRuntime* rt = start();
    if (!rt) return 2;
    GeasContract* c = NULL;
    GeasStatus resumed = geas_instance_resume(rt, dsn, k_key, 0, &c);
    printf("course resume %d fresh %d\n", resumed, c != NULL);
    int is_held = resumed == (GeasStatus)expect && (resumed == GEAS_OK) == (c != NULL);
    if (c) is_held = settle(c) == GEAS_COURSE_WAITING && is_held;
    if (c) let_go(c);
    is_held = cross_dump_rows(dsn) == 1 && is_held;
    c = NULL;
    GeasStatus claimed = geas_instance_claim(rt, dsn, k_key, k_desc.shape_hash, &c);
    printf("course claim %d fresh %d\n", claimed, c != NULL);
    is_held = claimed == (GeasStatus)expect && (claimed == GEAS_OK) == (c != NULL) && is_held;
    if (c) is_held = claim_took(c, dsn) && is_held;
    geas_runtime_shutdown(rt);
    is_held = cross_dump_rows(dsn) == 1 && is_held;
    printf("course %s: expected %d, resume %d, claim %d\n", is_held ? "ok" : "FAILED", expect,
           resumed, claimed);
    return is_held ? 0 : 1;
}
