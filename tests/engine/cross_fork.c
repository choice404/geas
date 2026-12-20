/* cross_fork: one contract whose course forks, parked by one engine in the
 * middle of its fork and stood back up by the other. The course is written
 * in the shape the compiler emits a together with branches: step 1 forks
 * three lanes, the first calling a and then b at steps 2 and 3, the second
 * calling c at step 4, the third reading the clock and ending, and after the
 * fork the course awaits the signal go at step 5. A call answers Some, or
 * None, which fires its lane, or a status, which stops it.
 *
 * The park run signs one instance for each scenario and parks it where the
 * scenario says: from inside a lane at one of its steps, with the lanes
 * before it done, fired, or stopped, so the row is a version 6 row with the
 * fork in flight; from a release a lane's body asks for, which the last
 * lane carries out with the lanes not yet started cut; or from the host
 * once the course stands past its fork, and from inside the course at the
 * fork's own step before the fork opens, both rows of version 5; or from
 * an autopark a lane arms, whose last row the release a body asks for
 * writes with the lane not yet started cut. The take
 * run resumes every key, then claims it, drives the signal, and parks it
 * back. One worker and a clock moved by hand, so both runs are a fixed walk
 * and two engines print the same text and leave the same rows.
 *
 *   cross_flow fork-park STORE
 *   cross_flow fork-take STORE */
#include "cross.h"
#include "cross_flow.h"
#include "diff_course.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

enum { P_A = 0, P_B, P_C, S_GO, NPLEDGES };
enum { CALL_SOME = 0, CALL_NONE, CALL_STATUS };
enum { NSLOTS = 8 };

/* Where one scenario parks: a lane and the step it parks at, or none; how
 * a answers; whether c's body asks for a release; whether the host parks
 * once the course settled; whether the course parks at the fork's step */
typedef struct Scenario {
    const char* key;
    int park_lane;
    uint32_t park_step;
    int a_answer;
    int is_release;
    int is_host;
    int is_before;
    int is_arm;
} Scenario;

static const Scenario k_scenarios[] = {
    { "lane0", 0, 2, CALL_SOME, 0, 0, 0, 0 },
    { "lane0b", 0, 3, CALL_SOME, 0, 0, 0, 0 },
    { "lane1", 1, 4, CALL_SOME, 0, 0, 0, 0 },
    { "fired", 1, 4, CALL_NONE, 0, 0, 0, 0 },
    { "stopped", 1, 4, CALL_STATUS, 0, 0, 0, 0 },
    { "release", 0, 2, CALL_SOME, 1, 0, 0, 0 },
    { "plain", -1, 0, CALL_SOME, 0, 1, 0, 0 },
    { "before", -1, 0, CALL_SOME, 0, 0, 1, 0 },
    { "cut", 0, 3, CALL_SOME, 1, 0, 0, 1 },
};
enum { NSCENARIOS = sizeof(k_scenarios) / sizeof(k_scenarios[0]) };

static const Scenario* g_now;
static const char* g_dsn;
static CourseHost g_host;
static int g_is_before_done;

static GeasValue int_val(int64_t i) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_INT;
    v.as.i = i;
    return v;
}

static GeasValue some_of(void* ctx, int64_t i) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_OPTION;
    GeasValue* box = geas_box(ctx);
    if (box) *box = int_val(i), v.tag = 1, v.as.box = box;
    return v;
}

/* ---- the bodies ---- */

static GeasStatus answer(void* ctx, uint32_t pledge, int how, GeasValue* out) {
    dc_note();
    printf("  body %u at %lld cancel %d\n", pledge, dc_now(), geas_cancel_requested(ctx));
    if (how == CALL_STATUS) return GEAS_ERR_TYPE;
    if (how == CALL_NONE) {
        memset(out, 0, sizeof(*out));
        out->ty = GEAS_TY_OPTION;
        return GEAS_OK;
    }
    *out = some_of(ctx, 10 + pledge);
    return GEAS_OK;
}

static GeasStatus body_a(void* ctx, const GeasValue* a, size_t n, GeasValue* out) {
    (void)a, (void)n;
    return answer(ctx, P_A, g_now ? g_now->a_answer : CALL_SOME, out);
}

static GeasStatus body_b(void* ctx, const GeasValue* a, size_t n, GeasValue* out) {
    (void)a, (void)n;
    return answer(ctx, P_B, CALL_SOME, out);
}

static GeasStatus body_c(void* ctx, const GeasValue* a, size_t n, GeasValue* out) {
    (void)a, (void)n;
    if (g_now && g_now->is_release) printf("  release from body %d\n", geas_contract_release(ctx));
    return answer(ctx, P_C, CALL_SOME, out);
}

/* ---- the lanes and the course ---- */

static uint32_t stopped(GeasCourseFrame* f, GeasStatus st) {
    f->status = st;
    return GEAS_COURSE_STOPPED;
}

/* The scenario's park from inside lane j at step */
static void lane_hook(void* ctx, int j, uint32_t step) {
    if (!g_now || g_now->park_lane != j || g_now->park_step != step) return;
    GeasStatus st = g_now->is_arm ? geas_contract_set_autopark(ctx, g_dsn, g_now->key)
                                  : geas_instance_park(ctx, g_dsn, g_now->key);
    printf("  lane %d %s at %u: %d", j, g_now->is_arm ? "arm" : "park", step, st);
    dc_print_lanes(ctx);
    printf("\n");
}

/* One call into slot; answers 0 to go on, else what the lane answers */
static uint32_t lane_call(void* ctx, GeasCourseFrame* f, int j, uint32_t pledge, uint32_t slot) {
    GeasValue arg = f->slots[0];
    GeasStatus st = geas_course_call(ctx, f, pledge, &arg, 1, &f->slots[slot]);
    printf("  lane %d step %u call %u: %d", j, f->step, pledge, st);
    dc_print_value(st == GEAS_OK ? &f->slots[slot] : NULL);
    printf("\n");
    if (st != GEAS_OK) return stopped(f, st);
    if (f->slots[slot].tag == 0) return GEAS_COURSE_FIRED;
    return 0;
}

#define CHECKPOINT(n)                                       \
    do {                                                    \
        f->step = (n);                                      \
        GeasStatus at = geas_course_checkpoint(ctx, f);     \
        if (at != GEAS_OK) return stopped(f, at);           \
    } while (0)

static uint32_t lane_0(void* ctx, GeasCourseFrame* f) {
    dc_note();
    printf("  lane 0 enter step %u\n", f->step);
    uint32_t end = 0;
    switch (f->step) {
    case 0: break;
    case 2: goto step_2;
    case 3: goto step_3;
    default: return stopped(f, GEAS_ERR_STATE);
    }
    CHECKPOINT(2);
step_2:
    lane_hook(ctx, 0, 2);
    if ((end = lane_call(ctx, f, 0, P_A, 2)) != 0) return end;
    CHECKPOINT(3);
step_3:
    lane_hook(ctx, 0, 3);
    if ((end = lane_call(ctx, f, 0, P_B, 3)) != 0) return end;
    return GEAS_COURSE_DONE;
}

static uint32_t lane_1(void* ctx, GeasCourseFrame* f) {
    dc_note();
    printf("  lane 1 enter step %u\n", f->step);
    uint32_t end = 0;
    switch (f->step) {
    case 0: break;
    case 4: goto step_4;
    default: return stopped(f, GEAS_ERR_STATE);
    }
    CHECKPOINT(4);
step_4:
    lane_hook(ctx, 1, 4);
    if ((end = lane_call(ctx, f, 1, P_C, 4)) != 0) return end;
    return GEAS_COURSE_DONE;
}

static uint32_t lane_2(void* ctx, GeasCourseFrame* f) {
    dc_note();
    printf("  lane 2 enter step %u\n", f->step);
    if (f->step != 0) return stopped(f, GEAS_ERR_STATE);
    f->slots[5] = int_val(geas_course_now(ctx));
    return GEAS_COURSE_DONE;
}

static const GeasCourseLane k_lanes[] = { { lane_0, 2, 3 }, { lane_1, 4, 4 }, { lane_2, 0, 0 } };

static uint32_t fork_step(void* ctx, GeasCourseFrame* f) {
    if (g_now && g_now->is_before && !g_is_before_done) {
        g_is_before_done = 1;
        printf("  course park before fork: %d\n", geas_instance_park(ctx, g_dsn, g_now->key));
    }
    uint32_t ready = GEAS_COURSE_WAIT;
    uint32_t fired = UINT32_MAX;
    GeasStatus st = geas_course_fork(ctx, f, k_lanes, 3, &ready, &fired);
    printf("  course fork: %d ready %u fired %d\n", st, ready, fired == UINT32_MAX ? -1 : (int)fired);
    if (st != GEAS_OK) return stopped(f, st);
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    if (fired != UINT32_MAX) return GEAS_COURSE_DONE;
    return 0;
}

static uint32_t course(void* ctx, GeasCourseFrame* f) {
    dc_note();
    printf("  course enter step %u\n", f->step);
    uint32_t end = 0;
    switch (f->step) {
    case 0: break;
    case 1: goto step_1;
    case 5: goto step_5;
    default: return stopped(f, GEAS_ERR_STATE);
    }
    f->slots[0] = int_val(2);
    CHECKPOINT(1);
step_1:
    if ((end = fork_step(ctx, f)) != 0) return end;
    CHECKPOINT(5);
step_5: {
    uint32_t ready = GEAS_COURSE_WAIT;
    GeasStatus st = geas_course_await(ctx, f, S_GO, 0, 0, &ready, &f->slots[6]);
    printf("  course await: %d ready %u\n", st, ready);
    if (st != GEAS_OK) return stopped(f, st);
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    return GEAS_COURSE_DONE;
}
}

static const GeasPledgeDesc k_pledges[NPLEDGES] = {
    { "a", NULL, 1, body_a, -1 }, { "b", NULL, 1, body_b, -1 },
    { "c", NULL, 1, body_c, -1 }, { "go", NULL, 0, NULL, -1 },
};
static const uint8_t k_kinds[NPLEDGES] = { GEAS_KIND_PLEDGE, GEAS_KIND_PLEDGE, GEAS_KIND_PLEDGE,
                                           GEAS_KIND_SIGNAL };
static const GeasContractDesc k_desc = {
    .name = "CrossFork", .version = 1, .shape_hash = 0xF0C6,
    .npledges = NPLEDGES, .pledges = k_pledges, .pledge_kinds = k_kinds,
    .course_fn = course, .course_nslots = NSLOTS, .course_hash = 0xF0C7,
};

/* ---- the host ---- */

static int start(const char* dsn) {
    g_dsn = dsn;
    dc_clock_set(5000);
    if (!dc_start(&g_host)) return 0;
    printf("fork register %d\n", geas_register_contract(g_host.rt, &k_desc));
    return dc_ready(&g_host);
}

static int finish(void) {
    dc_stop(&g_host);
    printf("done\n");
    return cross_dump_rows(g_dsn) < 0 ? 2 : 0;
}

static void info(const char* label, GeasContract* c) {
    GeasCourseInfo course_info = { .size = sizeof(course_info) };
    GeasStatus st = geas_course_info(c, &course_info);
    printf("%s info %d state %u step %u status %u contract %d", label, st, course_info.state,
           course_info.step, course_info.status, geas_contract_state(c));
    dc_print_lanes(c);
    printf("\n");
}

static void let_go(GeasContract* c) {
    GeasStatus released = geas_contract_release(c);
    dc_settle(&g_host, c);
    dc_forget(c);
    printf(" release %d free %d\n", released, geas_contract_free(c));
}

static void park_one(const Scenario* s) {
    g_now = s;
    g_is_before_done = 0;
    GeasContract* c = NULL;
    printf("scenario %s\n", s->key);
    GeasStatus st = geas_contract_sign(g_host.rt, k_desc.name, NULL, 0, 0, &c);
    dc_settle(&g_host, c);
    printf(" sign %d\n", st);
    if (st != GEAS_OK) return;
    info(" settled", c);
    if (s->is_host) printf(" host park %d\n", geas_instance_park(c, g_dsn, s->key));
    if (s->is_release) {
        dc_settle(&g_host, c);
        dc_forget(c);
        printf(" free %d\n", geas_contract_free(c));
    } else {
        let_go(c);
    }
    g_now = NULL;
    cross_dump_key(g_dsn, s->key);
}

int cross_fork_park(const char* dsn) {
    if (!start(dsn)) return 2;
    for (uint32_t i = 0; i < NSCENARIOS; i++) park_one(&k_scenarios[i]);
    return finish();
}

/* ---- the take ---- */

/* The signal's answer is printed once the course it wakes settled */
static void drive(GeasContract* c) {
    printf(" signal go\n");
    GeasStatus st = geas_signal(c, "go", NULL, 0);
    dc_settle(&g_host, c);
    printf(" signal go %d\n", st);
    info(" driven", c);
}

static void take_one(const Scenario* s) {
    GeasContract* c = NULL;
    printf("take %s resume\n", s->key);
    GeasStatus st = geas_instance_resume(g_host.rt, g_dsn, s->key, 0, &c);
    dc_settle(&g_host, c);
    printf(" resume %d fresh %d\n", st, c != NULL);
    if (c) info(" resumed", c), let_go(c);
    c = NULL;
    printf("take %s claim\n", s->key);
    st = geas_instance_claim(g_host.rt, g_dsn, s->key, k_desc.shape_hash, &c);
    dc_settle(&g_host, c);
    printf(" claim %d fresh %d\n", st, c != NULL);
    if (!c) return;
    info(" claimed", c);
    drive(c);
    printf(" park back %d\n", geas_instance_park(c, g_dsn, s->key));
    let_go(c);
}

int cross_fork_take(const char* dsn) {
    if (!start(dsn)) return 2;
    for (uint32_t i = 0; i < NSCENARIOS; i++) take_one(&k_scenarios[i]);
    return finish();
}

/* ---- what the row checks share ---- */

GeasStatus cross_fork_take_key(const char* key) {
    GeasContract* c = NULL;
    GeasStatus st = geas_instance_resume(g_host.rt, g_dsn, key, 0, &c);
    dc_settle(&g_host, c);
    printf(" resume %d fresh %d\n", st, c != NULL);
    if (c) info(" resumed", c), let_go(c);
    c = NULL;
    GeasStatus claimed = geas_instance_claim(g_host.rt, g_dsn, key, 0, &c);
    dc_settle(&g_host, c);
    printf(" claim %d fresh %d\n", claimed, c != NULL);
    if (c) info(" claimed", c), let_go(c);
    return st;
}

int cross_fork_start(const char* dsn) {
    return start(dsn);
}

int cross_fork_finish(void) {
    return finish();
}
