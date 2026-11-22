/* course_host.h: the host bodies skeleton/order_course.geas binds, for the
 * store gates that park the engine driven saga and resume it on another
 * runtime. The bodies answer the happy path every time, and reserve waits
 * for capture before it answers, so the two calls of the together land in
 * one order and the park row a test writes is the same bytes every run. A
 * course runtime starts enough workers that the wait never starves capture.
 * Include workflow_util.h first, it carries the clock and value helpers. */

#ifndef GEAS_TEST_COURSE_HOST_H
#define GEAS_TEST_COURSE_HOST_H

#include <time.h>

#define COURSE_SO "target/geas-out/liborder_course.geas.so"

/* The step the compiled course waits on the delivered signal at */
#define COURSE_STEP_SELECT 5

/* Real time a course gets before a gate calls it lost */
#define COURSE_WAIT_MS 5000

/* The workers a course runtime starts: the course holds one while it runs,
 * and the two calls of the together take one each, so reserve's wait for
 * capture never holds the worker capture needs */
#define COURSE_WORKERS 4

static atomic_int g_course_captured;

static void course_nap(void) {
    struct timespec ts = { .tv_sec = 0, .tv_nsec = 1000000L };
    nanosleep(&ts, NULL);
}

static GeasValue course_record(GeasValue* fields, size_t n) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_RECORD;
    v.as.list.data = fields;
    v.as.list.len = n;
    v.as.list.cap = n;
    return v;
}

static GeasStatus course_authorize(void* ctx, const GeasValue* a, size_t n, GeasValue* out) {
    if (n != 1 || a[0].ty != GEAS_TY_RECORD) return GEAS_ERR_TYPE;
    GeasValue fields[1] = { str_val("AUTH-1") };
    GeasValue auth = course_record(fields, 1);
    return result_of(ctx, 0, &auth, out);
}

static GeasStatus course_capture(void* ctx, const GeasValue* a, size_t n, GeasValue* out) {
    if (n != 1 || a[0].ty != GEAS_TY_RECORD) return GEAS_ERR_TYPE;
    GeasValue fields[2] = { str_val("RC-7"), int_val(100) };
    GeasValue receipt = course_record(fields, 2);
    GeasStatus st = result_of(ctx, 0, &receipt, out);
    atomic_store(&g_course_captured, 1);
    return st;
}

/* Waits for capture to have answered, so the together lands capture first */
static GeasStatus course_reserve(void* ctx, const GeasValue* a, size_t n, GeasValue* out) {
    if (n != 2 || a[1].ty != GEAS_TY_INT) return GEAS_ERR_TYPE;
    for (int i = 0; i < COURSE_WAIT_MS && !atomic_load(&g_course_captured); i++) course_nap();
    /* A moment more, so capture's own latch lands before this one does */
    for (int i = 0; i < 20; i++) course_nap();
    GeasValue fields[3] = { str_val("R-sku-1"), str_val("sku-1"), a[1] };
    GeasValue res = course_record(fields, 3);
    return result_of(ctx, 0, &res, out);
}

static GeasStatus course_ship(void* ctx, const GeasValue* a, size_t n, GeasValue* out) {
    if (n != 1 || a[0].ty != GEAS_TY_RECORD) return GEAS_ERR_TYPE;
    GeasValue fields[2] = { str_val("ACME"), str_val("T-1") };
    GeasValue tracking = course_record(fields, 2);
    return result_of(ctx, 0, &tracking, out);
}

static GeasStatus course_unit(void* ctx, const GeasValue* a, size_t n, GeasValue* out) {
    (void)a;
    (void)n;
    GeasValue unit;
    memset(&unit, 0, sizeof(unit));
    return result_of(ctx, 0, &unit, out);
}

/* A runtime on the fake clock with a worker for the course and one for
 * each call of the together */
static GeasRuntime* course_runtime(void) {
    GeasRuntimeConfig cfg = { .max_threads = COURSE_WORKERS };
    GeasRuntime* rt = NULL;
    if (geas_runtime_init(&cfg, &rt) != GEAS_OK) return NULL;
    if (geas_runtime_set_clock(rt, fake_now, fake_sleep, NULL) != GEAS_OK) {
        geas_runtime_shutdown(rt);
        return NULL;
    }
    return rt;
}

/* Loads the saga into rt and binds every abstract body */
static int course_bind(GeasRuntime* rt) {
    return geas_module_load(rt, COURSE_SO) == GEAS_OK &&
           geas_pledge_bind(rt, "OrderCourse.authorize", course_authorize) == GEAS_OK &&
           geas_pledge_bind(rt, "OrderCourse.capture", course_capture) == GEAS_OK &&
           geas_pledge_bind(rt, "OrderCourse.reserve", course_reserve) == GEAS_OK &&
           geas_pledge_bind(rt, "OrderCourse.ship", course_ship) == GEAS_OK &&
           geas_pledge_bind(rt, "OrderCourse.chase", course_unit) == GEAS_OK &&
           geas_pledge_bind(rt, "OrderCourse.refund", course_unit) == GEAS_OK;
}

/* Waits until the course rests on the delivered signal, 1 when it does */
static int course_wait_select(GeasContract* c) {
    for (int i = 0; i < COURSE_WAIT_MS; i++) {
        GeasCourseInfo info = { .size = sizeof(info) };
        GeasStatus st = geas_course_wait(c, 100, &info);
        if (st != GEAS_OK) return 0;
        if (info.state == GEAS_COURSE_WAITING && info.step == COURSE_STEP_SELECT) return 1;
        course_nap();
    }
    return 0;
}

/* Hands in the delivered signal and waits for the course to finish, 1 when
 * it finished with the saga fulfilled */
static int course_deliver_and_finish(GeasContract* c) {
    GeasValue fields[2] = { str_val("ACME"), str_val("T-1") };
    GeasValue tracking = course_record(fields, 2);
    if (geas_signal(c, "delivered", &tracking, 1) != GEAS_OK) return 0;
    GeasCourseInfo info = { .size = sizeof(info) };
    for (int i = 0; i < 50 && info.state != GEAS_COURSE_FINISHED; i++) {
        if (geas_course_wait(c, 100, &info) != GEAS_OK) return 0;
    }
    return info.state == GEAS_COURSE_FINISHED && geas_contract_state(c) == GEAS_FULFILLED;
}

#endif /* GEAS_TEST_COURSE_HOST_H */
