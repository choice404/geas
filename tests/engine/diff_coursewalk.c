/* diff_coursewalk: the ops a course walk draws from, shared by diff_course
 * and cross_flow. The course runs its own pledges, so the host's part is
 * the signals, the clock and its ticks, the reads, the cancel, the break,
 * and a call armed for a body, a wait, or a step to make from inside. Every
 * op prints what it is about to do, makes its call, settles, and prints
 * what the call answered, so whatever the course printed on the worker
 * meanwhile sits between the two lines */
#include "diff_course.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static GeasValue int_val(int64_t i) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_INT;
    v.as.i = i;
    return v;
}

static GeasValue str_val(const char* s) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_STRING;
    v.as.s.ptr = (uint8_t*)s;
    v.as.s.len = strlen(s);
    return v;
}

static const char* item_name(const CourseShape* s, uint32_t i) {
    return i < s->desc.npledges ? s->item_names[i] : "ghost";
}

/* ---- reads ---- */

/* The course as the host reads it: the whole struct, a struct that holds
 * the state alone, one too small for it, and the wait */
void dc_op_info(CourseWalk* w) {
    GeasCourseInfo info = { .size = sizeof(info) };
    GeasCourseInfo small = { .size = 8, .step = 77, .status = 78, .wait_due_ms = 79 };
    GeasCourseInfo tiny = { .size = 4 };
    GeasCourseInfo waited = { .size = sizeof(waited) };
    static const int64_t k_timeouts[] = { 0, 5, -1 };
    int64_t timeout = k_timeouts[dc_below(3)];
    GeasStatus st = geas_course_info(w->c, &info);
    GeasStatus small_st = geas_course_info(w->c, &small);
    GeasStatus tiny_st = geas_course_info(w->c, &tiny);
    GeasStatus wait_st = geas_course_wait(w->c, timeout, &waited);
    printf("info %d state %u step %u status %u due %" PRId64 " size %u | small %d %u %u %u | tiny %d",
           st, info.state, info.step, info.status, info.wait_due_ms, info.size, small_st,
           small.state, small.step, small.size, tiny_st);
    printf(" | wait %" PRId64 " %d state %u step %u | contract %d amended %u", timeout, wait_st,
           waited.state, waited.step, geas_contract_state(w->c), geas_contract_amended_from(w->c));
    dc_print_lanes(w->c);
    dc_op_lane_sizes(w);
    printf("\n");
}

/* A lane read into a struct that holds the state alone, one too small for
 * it, and a lane past any fork */
void dc_op_lane_sizes(CourseWalk* w) {
    GeasCourseLaneInfo small = { .size = 8, .step = 77, .status = 78 };
    GeasCourseLaneInfo tiny = { .size = 4 };
    GeasCourseLaneInfo past = { .size = sizeof(past) };
    GeasStatus small_st = geas_course_lane_info(w->c, 0, &small);
    GeasStatus tiny_st = geas_course_lane_info(w->c, 0, &tiny);
    GeasStatus past_st = geas_course_lane_info(w->c, 9, &past);
    printf(" | lane small %d %u %u %u %u tiny %d past %d", small_st, small.size, small.state,
           small.step, small.status, tiny_st, past_st);
}

static void read_items(GeasContract* c, const CourseShape* s) {
    printf(" lapsed");
    for (uint32_t i = 0; i < s->desc.npledges; i++) printf(" %d", geas_partial_lapsed(c, s->item_names[i]));
    for (uint32_t k = 0; k < s->desc.nsubs; k++) printf(" %d", s->subs[k] ? geas_partial_lapsed(c, s->subs[k]) : -1);
    printf(" | term %d remedies", geas_contract_term_lapsed(c));
    for (uint32_t r = 0; r < s->desc.nremedies; r++) printf(" %d", geas_remedy_state(c, s->remedy_names[r]));
    size_t nr = geas_partial_remedy_count(c);
    printf(" failed %zu", nr);
    for (size_t i = 0; i <= nr; i++) {
        const char* name = geas_partial_remedy_name(c, i);
        const GeasValue* err = NULL;
        GeasStatus st = geas_partial_remedy_error(c, i, &err);
        printf(" (%s %d %d %d", name ? name : "-", geas_partial_remedy_status(c, i),
               geas_partial_remedy_lapsed(c, i), st);
        dc_print_value(err);
        printf(")");
    }
}

void dc_op_partial(CourseWalk* w) {
    GeasContract* c = w->c;
    printf("partial state %d", geas_contract_state(c));
    for (int k = GEAS_ITEM_PENDING; k <= GEAS_ITEM_BROKEN; k++) {
        size_t n = geas_partial_count(c, (GeasItemState)k);
        printf(" [%d:", k);
        for (size_t i = 0; i <= n; i++) {
            const char* nm = geas_partial_name(c, (GeasItemState)k, i);
            printf(" %s", nm ? nm : "-");
        }
        printf("]");
    }
    size_t ne = geas_partial_nerrors(c);
    printf(" errors %zu", ne);
    for (size_t i = 0; i <= ne; i++) {
        const char* nm = NULL;
        const GeasValue* err = NULL;
        GeasStatus st = geas_partial_error(c, i, &nm, &err);
        printf(" (%d %s", st, nm ? nm : "-");
        dc_print_value(err);
        printf(")");
    }
    read_items(c, w->s);
    printf("\n");
}

static void op_payload(CourseWalk* w) {
    uint32_t i = dc_below(w->s->desc.npledges + 1);
    const GeasValue* payload = NULL;
    GeasStatus st = geas_signal_payload(w->c, item_name(w->s, i), &payload);
    printf("payload %s: %d", item_name(w->s, i), st);
    dc_print_value(payload);
    printf("\n");
}

/* ---- the calls that move the course ---- */

/* A signal of the shape most of the time, any item or none otherwise */
static uint32_t pick_signal(const CourseShape* s) {
    uint32_t signals[DC_ITEMS];
    uint32_t n = 0;
    for (uint32_t i = 0; i < s->desc.npledges; i++) {
        if (s->kinds[i] == GEAS_KIND_SIGNAL) signals[n++] = i;
    }
    if (n && dc_chance(80)) return signals[dc_below(n)];
    return dc_below(s->desc.npledges + 1);
}

static void signal_item(CourseWalk* w, uint32_t i, size_t nargs) {
    GeasValue args[3] = { int_val(5), int_val(6), int_val(7) };
    printf("signal %s nargs %zu at %lld\n", item_name(w->s, i), nargs, dc_now());
    GeasStatus st = geas_signal(w->c, item_name(w->s, i), args, nargs);
    dc_settle(w->host, w->c);
    printf(" signal %d state %d at %lld\n", st, geas_contract_state(w->c), dc_now());
}

void dc_op_signal(CourseWalk* w) {
    uint32_t i = pick_signal(w->s);
    size_t nargs = i < w->s->desc.npledges ? w->s->pledges[i].nargs : 1;
    if (dc_chance(8)) nargs = (nargs + 1) % 3;
    signal_item(w, i, nargs);
}

/* The synchronous fulfillment taken apart, the receipt waited once the
 * pool is idle: the wait ticks the instance when it finds it free, and a
 * body moves the clock, so a wait that raced the body would read either
 * clock */
static GeasStatus fulfill_settled(CourseWalk* w, const char* name, const GeasValue* args,
                                  size_t nargs, GeasValue* out) {
    GeasFuture* f = geas_pledge_fulfill(w->c, name, args, nargs, NULL, 0);
    if (!f) return GEAS_ERR_OOM;
    dc_settle(w->host, NULL);
    GeasStatus st = geas_future_wait(f, out);
    GeasStatus released = geas_future_release(f);
    return released != GEAS_OK ? released : st;
}

/* A host fulfillment, which a contract with a course refuses */
void dc_op_fulfill(CourseWalk* w) {
    uint32_t i = dc_below(w->s->desc.npledges + 1);
    GeasValue args[3] = { int_val(5), int_val(6), int_val(7) };
    size_t nargs = i < w->s->desc.npledges ? w->s->pledges[i].nargs : 1;
    GeasValue out;
    memset(&out, 0, sizeof(out));
    printf("fulfill %s nargs %zu at %lld\n", item_name(w->s, i), nargs, dc_now());
    GeasStatus st = fulfill_settled(w, item_name(w->s, i), args, nargs, &out);
    dc_settle(w->host, w->c);
    printf(" fulfill %d value", st);
    dc_print_value(st == GEAS_OK ? &out : NULL);
    printf(" state %d at %lld\n", geas_contract_state(w->c), dc_now());
}

/* The clock moved and a tick, on the instance or over the runtime */
void dc_op_clock(CourseWalk* w) {
    long long step = (long long)dc_below(30) * 10;
    int is_runtime = dc_chance(35);
    dc_clock_move(step);
    printf("clock +%lld now %lld tick %s\n", step, dc_now(), is_runtime ? "runtime" : "instance");
    GeasStatus st = is_runtime ? geas_runtime_tick(w->host->rt) : geas_instance_tick(w->c);
    dc_settle(w->host, w->c);
    printf(" tick %d state %d at %lld\n", st, geas_contract_state(w->c), dc_now());
}

void dc_op_cancel(CourseWalk* w) {
    printf("cancel\n");
    GeasStatus st = geas_contract_request_cancel(w->c);
    dc_settle(w->host, w->c);
    printf(" cancel %d requested %d\n", st, geas_cancel_requested(w->c));
}

void dc_op_break(CourseWalk* w) {
    printf("break at %lld\n", dc_now());
    GeasStatus st = geas_contract_break(w->c);
    dc_settle(w->host, w->c);
    printf(" break %d state %d at %lld\n", st, geas_contract_state(w->c), dc_now());
}

/* Arms one call from inside. A wait and a step make only the calls that
 * end nothing there, a body any of them */
void dc_op_inside(CourseWalk* w, int with_park) {
    static const int k_mild[] = { DC_DO_CANCEL, DC_DO_INFO, DC_DO_MISUSE, DC_DO_INFO };
    static const int k_body[] = { DC_DO_RELEASE, DC_DO_BREAK, DC_DO_CANCEL, DC_DO_INFO, DC_DO_MISUSE };
    static const int k_places[] = { DC_AT_SLEEP, DC_AT_SLEEP, DC_AT_SLEEP, DC_AT_BODY, DC_AT_BODY,
                                    DC_AT_REMEDY, DC_AT_STEP };
    int where = k_places[dc_below(7)];
    /* A course with a fork aims half its calls at a lane */
    if (w->s->fork_at && dc_chance(50)) where = dc_chance(50) ? DC_AT_LANE : DC_AT_LANE_BODY;
    int is_body = where == DC_AT_BODY || where == DC_AT_LANE_BODY;
    int what = is_body ? k_body[dc_below(5)] : k_mild[dc_below(4)];
    if (with_park && dc_chance(55)) what = dc_chance(85) ? DC_DO_PARK : DC_DO_ARM;
    printf("inside arm %d do %d\n", where, what);
    if (where == DC_AT_SLEEP && dc_chance(50)) dc_script_fail_once();
    dc_inside(where, what, w->dsn, w->key);
    if (what == DC_DO_ARM) w->is_armed = 1;
}

/* A park armed for the first retry wait, every pledge failing once so a
 * call with a retry reaches one */
static void arm_wait_park(CourseWalk* w) {
    printf("inside arm %d do %d\n", DC_AT_SLEEP, DC_DO_PARK);
    dc_script_fail_once();
    dc_inside(DC_AT_SLEEP, DC_DO_PARK, w->dsn, w->key);
}

/* ---- the walk ---- */

GeasStatus dc_sign(CourseWalk* w, uint32_t n, const char* label) {
    GeasVowBinding vow;
    memset(&vow, 0, sizeof(vow));
    size_t nvows = w->s->desc.nvows && dc_chance(30) ? 1 : 0;
    if (nvows) {
        vow.name = w->s->vow_names[0];
        vow.value = w->s->vows[0].ty == GEAS_TY_STRING ? str_val("signed") : int_val(321);
        if (dc_chance(8)) vow.value = int_val(1), vow.value.ty = GEAS_TY_BOOL;
    }
    dc_inside(DC_AT_NONE, 0, NULL, NULL);
    dc_seen(NULL);
    dc_rescript();
    /* Armed before the sign, the call lands in the course's first run */
    if (w->is_wait_park || (w->dsn && dc_chance(20))) arm_wait_park(w);
    else if (dc_chance(25)) dc_op_inside(w, w->dsn != NULL);
    printf("%s %u sign %s vows %zu at %lld\n", label, n, w->s->name, nvows, dc_now());
    dc_print_scripts(w->s);
    GeasStatus st = geas_contract_sign(w->host->rt, w->s->name, nvows ? &vow : NULL, nvows, 0, &w->c);
    if (st != GEAS_OK) w->c = NULL;
    dc_settle(w->host, w->c);
    printf(" sign %d at %lld\n", st, dc_now());
    if (st == GEAS_OK) dc_op_info(w);
    return st;
}

/* A free of a live instance is refused; one a break ended goes, and the
 * walk with it */
static void op_free(CourseWalk* w) {
    GeasContract* c = w->c;
    GeasStatus st = geas_contract_free(c);
    printf("free %d\n", st);
    if (st != GEAS_OK) return;
    dc_forget(c);
    w->c = NULL;
}

void dc_walk(CourseWalk* w, uint32_t max_ops) {
    uint32_t nops = 1 + dc_below(max_ops);
    for (uint32_t i = 0; i < nops && w->c; i++) {
        uint32_t op = dc_below(100);
        if (op < 26) dc_op_signal(w);
        else if (op < 48) dc_op_clock(w);
        else if (op < 56) dc_op_info(w);
        else if (op < 63) dc_op_partial(w);
        else if (op < 68) dc_rescript(), dc_print_scripts(w->s);
        else if (op < 71) dc_op_cancel(w);
        else if (op < 75) dc_op_break(w);
        else if (op < 86) dc_op_inside(w, 0);
        else if (op < 91) dc_op_fulfill(w);
        else if (op < 95) op_payload(w);
        else op_free(w);
    }
}

static int is_course_over(GeasContract* c) {
    GeasCourseInfo info = { .size = sizeof(info) };
    geas_course_info(c, &info);
    return info.state != GEAS_COURSE_RUNNING && info.state != GEAS_COURSE_WAITING;
}

void dc_drive(CourseWalk* w, uint32_t rounds) {
    dc_script_ok();
    for (uint32_t r = 0; r < rounds && w->c && !is_course_over(w->c); r++) {
        printf("drive round %u\n", r);
        for (uint32_t i = 0; i < w->s->desc.npledges; i++) {
            if (w->s->kinds[i] == GEAS_KIND_SIGNAL) signal_item(w, i, w->s->pledges[i].nargs);
        }
        dc_clock_move(400);
        printf("drive clock now %lld\n", dc_now());
        GeasStatus st = geas_instance_tick(w->c);
        dc_settle(w->host, w->c);
        printf(" tick %d state %d\n", st, geas_contract_state(w->c));
    }
    if (w->c) dc_op_info(w);
}

void dc_close(CourseWalk* w) {
    if (!w->c) return;
    dc_op_partial(w);
    dc_op_info(w);
    dc_op_break(w);
    dc_op_info(w);
    dc_forget(w->c);
    printf("end free %d\n", geas_contract_free(w->c));
    w->c = NULL;
    dc_inside(DC_AT_NONE, 0, NULL, NULL);
}
