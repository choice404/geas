/* diff_courselanewait: lanes that wait, on scripted walks. One contract
 * whose course awaits the signal ready at step 0, then forks three lanes in
 * the shape the compiler emits branches that wait: the first awaits go at
 * step 2 and calls a at step 3, the second awaits go with a within of 50 at
 * step 4 and sleeps 30 at step 5, the third selects at step 6 between the
 * signal stop and a timeout of 80. stop carries a within of 300, and the
 * contract a term of 320 of its own, whose lapse breaks it. After the fork
 * the course ends at step 7.
 *
 * Each script is a string of ops the host runs one at a time, settling and
 * printing the course and every lane after each: the three signals, the
 * clock moved by a step of ten with a runtime tick, a park, a row read back
 * by resume or by claim on a fresh handle, a break, a cancel request, a
 * release, and an autopark armed. Together they cover a signal before the
 * lanes wait and after, two lanes on one signal, a sleep and a within
 * falling due, both arms of the select, a park, a resume, and a claim while
 * lanes rest, and every cut. One worker and the hand moved clock of
 * diff_coursehost.c, so every engine prints the same text */
#include "cross.h"
#include "diff_course.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

enum { P_A = 0, S_READY, S_GO, S_STOP, NPLEDGES };
enum { NSLOTS = 10 };

typedef struct Script {
    const char* key;
    const char* ops;
} Script;

static const Script k_scripts[] = {
    { "after", "riggi3i5i" },
    { "before", "grii3i5i" },
    { "stop", "risigi3i" },
    { "timeout", "ri5i3igi" },
    { "drift", "r2i2igi9i" },
    { "rest", "rpkRigi3i5ipk" },
    { "claim", "r2ipkCi3ig9ipk" },
    { "break", "rpibik" },
    { "cancel", "rixigi" },
    { "release", "raigek" },
    { "lapse", "ri9999ik" },
    { "arm", "arikgik5ik" },
    { "early", "r3pk5Ri" },
};
enum { NSCRIPTS = sizeof(k_scripts) / sizeof(k_scripts[0]) };

static const char* g_dsn;

static GeasValue int_val(int64_t i) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_INT;
    v.as.i = i;
    return v;
}

static uint32_t stopped(GeasCourseFrame* f, GeasStatus st) {
    f->status = st;
    return GEAS_COURSE_STOPPED;
}

/* ---- the body ---- */

static GeasStatus body_a(void* ctx, const GeasValue* a, size_t n, GeasValue* out) {
    (void)a, (void)n;
    dc_note();
    printf("  body a at %lld cancel %d\n", dc_now(), geas_cancel_requested(ctx));
    *out = int_val(41);
    return GEAS_OK;
}

/* ---- the waits ---- */

/* The answer of a wait on f: 0 to go on, else what the caller answers */
static uint32_t wait_answer(GeasCourseFrame* f, GeasStatus st, uint32_t ready) {
    if (st != GEAS_OK) return stopped(f, st);
    return ready == GEAS_COURSE_READY ? 0 : GEAS_COURSE_SUSPENDED;
}

static uint32_t await_go(void* ctx, GeasCourseFrame* f, const char* who, int has_within) {
    uint32_t ready = 7;
    GeasValue out;
    memset(&out, 0, sizeof(out));
    GeasStatus st = geas_course_await(ctx, f, S_GO, has_within, 50, &ready, &out);
    printf("  %s step %u await go within %d: %d ready %u", who, f->step, has_within, st, ready);
    if (st == GEAS_OK && ready == GEAS_COURSE_READY) dc_print_value(&out);
    printf(" due %" PRId64 " wait %u at %lld\n", f->wait_due_ms, f->wait_step, dc_now());
    if (st == GEAS_OK && ready == GEAS_COURSE_READY) f->slots[f->step] = out;
    return wait_answer(f, st, ready);
}

static uint32_t sleep_for(void* ctx, GeasCourseFrame* f, const char* who, int64_t ms) {
    uint32_t ready = 7;
    GeasStatus st = geas_course_sleep(ctx, f, ms, &ready);
    printf("  %s step %u sleep %" PRId64 ": %d ready %u due %" PRId64 " wait %u at %lld\n", who,
           f->step, ms, st, ready, f->wait_due_ms, f->wait_step, dc_now());
    return wait_answer(f, st, ready);
}

static uint32_t select_stop(void* ctx, GeasCourseFrame* f) {
    GeasCourseArm arms[2] = { { 0, S_STOP, 0 }, { 1, 0, 80 } };
    uint32_t ready = 7;
    uint32_t chosen = 9;
    GeasValue payload;
    memset(&payload, 0, sizeof(payload));
    GeasStatus st = geas_course_select(ctx, f, arms, 2, &ready, &chosen, &payload);
    printf("  lane 2 step %u select: %d ready %u chosen %u", f->step, st, ready, chosen);
    if (st == GEAS_OK && ready == GEAS_COURSE_READY) dc_print_value(&payload);
    printf(" due %" PRId64 " wait %u at %lld\n", f->wait_due_ms, f->wait_step, dc_now());
    if (st == GEAS_OK && ready == GEAS_COURSE_READY) f->slots[f->step] = int_val(chosen);
    return wait_answer(f, st, ready);
}

#define CHECKPOINT(n)                                       \
    do {                                                    \
        f->step = (n);                                      \
        GeasStatus at = geas_course_checkpoint(ctx, f);     \
        if (at != GEAS_OK) return stopped(f, at);           \
    } while (0)

/* ---- the lanes ---- */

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
    if ((end = await_go(ctx, f, "lane 0", 0)) != 0) return end;
    CHECKPOINT(3);
step_3: {
    GeasStatus st = geas_course_call(ctx, f, P_A, &f->slots[0], 1, &f->slots[3]);
    printf("  lane 0 step 3 call a: %d\n", st);
    if (st != GEAS_OK) return stopped(f, st);
    return GEAS_COURSE_DONE;
}
}

static uint32_t lane_1(void* ctx, GeasCourseFrame* f) {
    dc_note();
    printf("  lane 1 enter step %u\n", f->step);
    uint32_t end = 0;
    switch (f->step) {
    case 0: break;
    case 4: goto step_4;
    case 5: goto step_5;
    default: return stopped(f, GEAS_ERR_STATE);
    }
    CHECKPOINT(4);
step_4:
    if ((end = await_go(ctx, f, "lane 1", 1)) != 0) return end;
    CHECKPOINT(5);
step_5:
    if ((end = sleep_for(ctx, f, "lane 1", 30)) != 0) return end;
    return GEAS_COURSE_DONE;
}

static uint32_t lane_2(void* ctx, GeasCourseFrame* f) {
    dc_note();
    printf("  lane 2 enter step %u\n", f->step);
    uint32_t end = 0;
    if (f->step != 0 && f->step != 6) return stopped(f, GEAS_ERR_STATE);
    if (f->step == 0) CHECKPOINT(6);
    if ((end = select_stop(ctx, f)) != 0) return end;
    return GEAS_COURSE_DONE;
}

static const GeasCourseLane k_lanes[] = { { lane_0, 2, 3 }, { lane_1, 4, 5 }, { lane_2, 6, 6 } };

/* ---- the course ---- */

static uint32_t fork_step(void* ctx, GeasCourseFrame* f) {
    uint32_t ready = 7;
    uint32_t fired = 9;
    GeasStatus st = geas_course_fork(ctx, f, k_lanes, 3, &ready, &fired);
    printf("  course fork: %d ready %u fired %d at %lld\n", st, ready,
           fired == UINT32_MAX ? -1 : (int)fired, dc_now());
    if (st != GEAS_OK) return stopped(f, st);
    return ready == GEAS_COURSE_READY ? 0 : GEAS_COURSE_SUSPENDED;
}

static uint32_t course(void* ctx, GeasCourseFrame* f) {
    dc_note();
    dc_seen(ctx);
    printf("  course enter step %u\n", f->step);
    uint32_t end = 0;
    switch (f->step) {
    case 0: break;
    case 1: goto step_1;
    case 7: goto step_7;
    default: return stopped(f, GEAS_ERR_STATE);
    }
    f->slots[0] = int_val(2);
    {
        uint32_t ready = 7;
        GeasValue out;
        memset(&out, 0, sizeof(out));
        GeasStatus st = geas_course_await(ctx, f, S_READY, 0, 0, &ready, &out);
        printf("  course step 0 await ready: %d ready %u\n", st, ready);
        if ((end = wait_answer(f, st, ready)) != 0) return end;
    }
    CHECKPOINT(1);
step_1:
    if ((end = fork_step(ctx, f)) != 0) return end;
    CHECKPOINT(7);
step_7:
    printf("  course done at %lld\n", dc_now());
    return GEAS_COURSE_DONE;
}

static const GeasPledgeDesc k_pledges[NPLEDGES] = {
    { "a", NULL, 1, body_a, -1 }, { "ready", NULL, 0, NULL, -1 },
    { "go", NULL, 0, NULL, -1 }, { "stop", NULL, 1, NULL, -1 },
};
static const uint8_t k_kinds[NPLEDGES] = { GEAS_KIND_PLEDGE, GEAS_KIND_SIGNAL, GEAS_KIND_SIGNAL,
                                           GEAS_KIND_SIGNAL };
static const GeasTermDesc k_terms[NPLEDGES] = { [S_STOP] = { .within_ms = 300 } };
static const GeasContractDesc k_desc = {
    .name = "LaneWait", .version = 1, .shape_hash = 0x1A9E,
    .npledges = NPLEDGES, .pledges = k_pledges, .pledge_kinds = k_kinds,
    .pledge_terms = k_terms, .course_fn = course, .course_nslots = NSLOTS,
    .term_ms = 320, .course_hash = 0x1A9F,
};

void dc_lane_wait_register(GeasRuntime* rt) {
    printf("lane wait register %d\n", geas_register_contract(rt, &k_desc));
}

/* ---- the ops ---- */

static void show(GeasContract* c) {
    GeasCourseInfo info = { .size = sizeof(info) };
    GeasStatus st = geas_course_info(c, &info);
    printf(" info %d state %u step %u status %u due %" PRId64 " contract %d", st, info.state,
           info.step, info.status, info.wait_due_ms, geas_contract_state(c));
    dc_print_lanes(c);
    printf("\n");
}

static void let_go(CourseHost* h, GeasContract* c, const char* what) {
    GeasStatus released = geas_contract_release(c);
    dc_settle(h, c);
    dc_forget(c);
    printf(" %s release %d free %d\n", what, released, geas_contract_free(c));
}

/* The row under key on a fresh handle, the old one let go first */
static GeasContract* take(CourseHost* h, GeasContract* c, const char* key, int is_claim) {
    if (c) let_go(h, c, "take");
    GeasContract* fresh = NULL;
    GeasStatus st = is_claim ? geas_instance_claim(h->rt, g_dsn, key, k_desc.shape_hash, &fresh)
                             : geas_instance_resume(h->rt, g_dsn, key, 0, &fresh);
    dc_settle(h, fresh);
    printf(" %s %d fresh %d\n", is_claim ? "claim" : "resume", st, fresh != NULL);
    return fresh;
}

static GeasContract* sign(CourseHost* h) {
    GeasContract* c = NULL;
    GeasStatus st = geas_contract_sign(h->rt, k_desc.name, NULL, 0, 0, &c);
    dc_settle(h, c);
    printf(" sign %d\n", st);
    return st == GEAS_OK ? c : NULL;
}

static GeasStatus signal_of(GeasContract* c, char op) {
    if (op == 'r') return geas_signal(c, "ready", NULL, 0);
    if (op == 'g') return geas_signal(c, "go", NULL, 0);
    GeasValue payload = int_val(7);
    return geas_signal(c, "stop", &payload, 1);
}

static void clock_op(CourseHost* h, GeasContract* c, char op) {
    dc_clock_move((op - '0') * 10);
    printf("clock +%d now %lld\n", (op - '0') * 10, dc_now());
    GeasStatus st = geas_runtime_tick(h->rt);
    dc_settle(h, c);
    printf(" tick %d\n", st);
}

/* One op on the handle c; answers the handle the walk drives from here on */
static GeasContract* run_op(CourseHost* h, GeasContract* c, const char* key, char op) {
    printf("op %c at %lld\n", op, dc_now());
    GeasStatus st = GEAS_OK;
    switch (op) {
    case 'r': case 'g': case 's': st = signal_of(c, op); break;
    case 'p': st = geas_instance_park(c, g_dsn, key); break;
    case 'b': st = geas_contract_break(c); break;
    case 'x': st = geas_contract_request_cancel(c); break;
    case 'a': st = geas_contract_set_autopark(c, g_dsn, key); break;
    case 'e': let_go(h, c, "end"); return NULL;
    case 'i': show(c); return c;
    default: break;
    }
    dc_settle(h, c);
    printf(" op %c: %d\n", op, st);
    return c;
}

/* The ops that need no handle: a sign, a take, a row read, and the clock */
static GeasContract* run_any(CourseHost* h, GeasContract* c, const char* key, char op) {
    if (op == 'n') return sign(h);
    if (op == 'R' || op == 'C') return take(h, c, key, op == 'C');
    if (op == 'k') {
        cross_dump_key(g_dsn, key);
        return c;
    }
    if (op >= '1' && op <= '9') {
        clock_op(h, c, op);
        return c;
    }
    return c ? run_op(h, c, key, op) : NULL;
}

GeasContract* dc_lane_wait_ops(CourseHost* h, GeasContract* c, const char* dsn, const char* key,
                               const char* ops) {
    g_dsn = dsn;
    for (const char* op = ops; *op; op++) c = run_any(h, c, key, *op);
    return c;
}

void dc_lane_wait_close(CourseHost* h, GeasContract* c) {
    if (!c) return;
    show(c);
    let_go(h, c, "close");
}

void dc_lane_wait_walks(CourseHost* h, const char* dsn) {
    for (uint32_t i = 0; i < NSCRIPTS; i++) {
        const Script* s = &k_scripts[i];
        printf("wait case %s %s\n", s->key, s->ops);
        GeasContract* c = dc_lane_wait_ops(h, NULL, dsn, s->key, "n");
        c = dc_lane_wait_ops(h, c, dsn, s->key, s->ops);
        dc_lane_wait_close(h, c);
    }
}
