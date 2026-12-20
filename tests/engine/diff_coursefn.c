/* diff_coursefn: the course function every course shape names, and the
 * pledge and remedy bodies behind it. A course is a table of steps, and the
 * function is the state machine a compiled course is: it stores the step and
 * calls the checkpoint before every operation, polls the operation again
 * each time it is entered at its step, keeps every result in the frame's
 * slots, and after a status that is not GEAS_OK touches no slot, sets the
 * frame's status, and answers STOPPED. Every operation prints what it
 * answered. The bodies follow a script the host drew: so many failures by
 * status or by Err variant, then the last answer, each moving the clock */
#include "diff_course.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

enum { ADVANCE = DC_ADVANCE };

typedef struct Script {
    atomic_int fail_left;
    atomic_int fail_kind;
    atomic_int final;
    atomic_int step_ms;
} Script;

static Script g_pledge[DC_ITEMS];
static Script g_remedy[DC_REMEDIES];
static const CourseShape* g_bound[DC_BOUND];
static uint32_t g_nbound;

/* The call dc_inside left for a body, a wait, or a step to make */
static atomic_int g_inside_where;
static atomic_int g_inside_what;
static const char* g_inside_dsn;
static const char* g_inside_key;

/* ---- values ---- */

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

void dc_print_value(const GeasValue* v) {
    if (!v) printf(" none");
    else if (v->ty == GEAS_TY_SUM) printf(" sum%u", v->tag);
    else if (v->ty == GEAS_TY_INT) printf(" %" PRId64, v->as.i);
    else if (v->ty == GEAS_TY_UNIT) printf(" unit");
    else if (v->ty == GEAS_TY_STRING) printf(" str%" PRIu64, v->as.s.len);
    else if (v->ty == GEAS_TY_TUPLE) printf(" tuple%" PRIu64, v->as.list.len);
    else if (v->ty == GEAS_TY_RESULT) printf(" %s", v->tag ? "Err" : "Ok"), dc_print_value(v->as.box);
    else if (v->ty == GEAS_TY_OPTION) printf(" %s", v->tag ? "Some" : "None"), dc_print_value(v->tag ? v->as.box : NULL);
    else printf(" ty%u", v->ty);
}

/* ---- the call from inside ---- */

void dc_inside(int where, int what, const char* dsn, const char* key) {
    g_inside_dsn = dsn;
    g_inside_key = key;
    atomic_store(&g_inside_what, what);
    atomic_store(&g_inside_where, where);
}

int dc_inside_pending(void) {
    return atomic_load(&g_inside_where) != DC_AT_NONE;
}

/* The operations and the waits a body, a wait, or another frame may not
 * make on a course */
static void misuse(GeasContract* c) {
    GeasCourseFrame frame;
    memset(&frame, 0, sizeof(frame));
    uint32_t ready = 7;
    GeasValue out;
    memset(&out, 0, sizeof(out));
    GeasCourseInfo info = { .size = sizeof(info) };
    GeasStatus slept = geas_course_sleep(c, &frame, 5, &ready);
    GeasStatus called = geas_course_call(c, &frame, 0, NULL, 0, &out);
    GeasStatus marked = geas_course_checkpoint(c, &frame);
    GeasStatus waited = geas_course_wait(c, 0, &info);
    /* A host fulfillment of a course's pledge is refused before its body */
    GeasStatus fulfilled = info.state == GEAS_COURSE_NONE
        ? GEAS_OK : geas_pledge_fulfill_sync(c, "p0", NULL, 0, NULL, 0, &out);
    printf("  misuse sleep %d ready %u call %d checkpoint %d wait %d state %u step %u fulfill %d\n",
           slept, ready, called, marked, waited, info.state, info.step, fulfilled);
}

/* The armed call, made before anything is printed, since a break delivers
 * its events from inside the call */
static GeasStatus inside_call(int what, GeasContract* c) {
    switch (what) {
    case DC_DO_PARK: return geas_instance_park(c, g_inside_dsn, g_inside_key);
    case DC_DO_RELEASE: return geas_contract_release(c);
    case DC_DO_BREAK: return geas_contract_break(c);
    case DC_DO_CANCEL: return geas_contract_request_cancel(c);
    case DC_DO_ARM: return geas_contract_set_autopark(c, g_inside_dsn, g_inside_key);
    default: return GEAS_OK;
    }
}

void dc_inside_fire(int where, GeasContract* c) {
    if (atomic_load(&g_inside_where) != where || !c) return;
    atomic_store(&g_inside_where, DC_AT_NONE);
    int what = atomic_load(&g_inside_what);
    if (what == DC_DO_MISUSE) misuse(c);
    GeasStatus done = inside_call(what, c);
    GeasCourseInfo info = { .size = sizeof(info) };
    GeasStatus st = geas_course_info(c, &info);
    printf("  inside %d do %d: %d info %d state %u step %u contract %d cancel %d", where, what,
           done, st, info.state, info.step, geas_contract_state(c), geas_cancel_requested(c));
    dc_print_lanes(c);
    printf("\n");
}

/* ---- the bodies ---- */

static GeasValue result_of(void* ctx, int is_err, const GeasValue* payload) {
    GeasValue r;
    memset(&r, 0, sizeof(r));
    r.ty = GEAS_TY_RESULT;
    r.tag = is_err ? 1 : 0;
    if (!payload) return r;
    GeasValue* box = geas_box(ctx);
    if (box) *box = *payload;
    r.as.box = box;
    return r;
}

/* kind 0 a status, 1 and 2 an Err of variant 0 and 1, 3 an Err that is
 * no sum, 4 Ok with an Int, 5 Ok with Unit */
static GeasStatus scripted(void* ctx, int kind, int64_t tag, GeasValue* out) {
    GeasValue sum;
    memset(&sum, 0, sizeof(sum));
    sum.ty = GEAS_TY_SUM;
    sum.tag = (uint32_t)(kind - 1);
    GeasValue plain = int_val(tag);
    switch (kind) {
    case 0: return GEAS_ERR_TYPE;
    case 1:
    case 2: *out = result_of(ctx, 1, &sum); return GEAS_OK;
    case 3: *out = result_of(ctx, 1, &plain); return GEAS_OK;
    case 4: *out = result_of(ctx, 0, &plain); return GEAS_OK;
    default: *out = result_of(ctx, 0, NULL); return GEAS_OK;
    }
}

static GeasStatus play(Script* s, void* ctx, int64_t tag, GeasValue* out) {
    dc_clock_move(atomic_load(&s->step_ms));
    if (atomic_load(&s->fail_left) > 0) {
        atomic_fetch_sub(&s->fail_left, 1);
        return scripted(ctx, atomic_load(&s->fail_kind), tag, out);
    }
    return scripted(ctx, atomic_load(&s->final), tag, out);
}

static GeasStatus body_at(uint32_t i, void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    dc_note();
    dc_seen(ctx);
    int64_t arg = nargs && args[0].ty == GEAS_TY_INT ? args[0].as.i : -1;
    printf("  body %u nargs %zu arg %" PRId64 " at %lld cancel %d\n", i, nargs, arg, dc_now(),
           geas_cancel_requested(ctx));
    dc_inside_fire(DC_AT_BODY, ctx);
    if (dc_lane_calling()) dc_inside_fire(DC_AT_LANE_BODY, ctx);
    return play(&g_pledge[i], ctx, 40 + (int64_t)i, out);
}

static GeasStatus remedy_at(uint32_t r, void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    dc_note();
    dc_seen(ctx);
    int64_t arg = nargs && args[0].ty == GEAS_TY_INT ? args[0].as.i : -1;
    printf("  remedy %u nargs %zu arg %" PRId64 " ty %u at %lld cancel %d\n", r, nargs, arg,
           nargs ? args[0].ty : 0, dc_now(), geas_cancel_requested(ctx));
    dc_inside_fire(DC_AT_REMEDY, ctx);
    return play(&g_remedy[r], ctx, 70 + (int64_t)r, out);
}

#define BODY(i) \
    static GeasStatus body_##i(void* ctx, const GeasValue* a, size_t n, GeasValue* out) { \
        return body_at(i, ctx, a, n, out); \
    }
BODY(0) BODY(1) BODY(2) BODY(3) BODY(4) BODY(5) BODY(6) BODY(7)

#define REMEDY(r) \
    static GeasStatus remedy_##r(void* ctx, const GeasValue* a, size_t n, GeasValue* out) { \
        return remedy_at(r, ctx, a, n, out); \
    }
REMEDY(0) REMEDY(1) REMEDY(2)

GeasPledgeFn dc_body(uint32_t i) {
    static const GeasPledgeFn k_bodies[DC_ITEMS] = { body_0, body_1, body_2, body_3,
                                                     body_4, body_5, body_6, body_7 };
    return k_bodies[i % DC_ITEMS];
}

GeasPledgeFn dc_remedy(uint32_t r) {
    static const GeasPledgeFn k_remedies[DC_REMEDIES] = { remedy_0, remedy_1, remedy_2 };
    return k_remedies[r % DC_REMEDIES];
}

/* ---- the scripts ---- */

static void gen_script(Script* s) {
    atomic_store(&s->fail_left, dc_chance(40) ? (int)dc_below(4) : 0);
    atomic_store(&s->fail_kind, dc_chance(45) ? 0 : (int)dc_below(4));
    atomic_store(&s->final, dc_chance(82) ? 4 + (int)dc_below(2) : (int)dc_below(4));
    atomic_store(&s->step_ms, dc_chance(30) ? (int)dc_below(6) * 10 : 0);
}

void dc_rescript(void) {
    for (uint32_t i = 0; i < DC_ITEMS; i++) gen_script(&g_pledge[i]);
    for (uint32_t r = 0; r < DC_REMEDIES; r++) gen_script(&g_remedy[r]);
}

void dc_script_ok(void) {
    for (uint32_t i = 0; i < DC_ITEMS; i++) {
        atomic_store(&g_pledge[i].fail_left, 0);
        atomic_store(&g_pledge[i].final, 4);
        atomic_store(&g_pledge[i].step_ms, 0);
    }
    for (uint32_t r = 0; r < DC_REMEDIES; r++) {
        atomic_store(&g_remedy[r].fail_left, 0);
        atomic_store(&g_remedy[r].final, 4);
        atomic_store(&g_remedy[r].step_ms, 0);
    }
}

void dc_script_fail_once(void) {
    for (uint32_t i = 0; i < DC_ITEMS; i++) {
        atomic_store(&g_pledge[i].fail_left, 1);
        atomic_store(&g_pledge[i].fail_kind, 0);
    }
    printf("script fail once\n");
}

static void print_script(const char* label, uint32_t i, Script* s) {
    printf(" %s%u %d/%d/%d/%d", label, i, atomic_load(&s->fail_left), atomic_load(&s->fail_kind),
           atomic_load(&s->final), atomic_load(&s->step_ms));
}

void dc_print_scripts(const CourseShape* s) {
    printf("scripts");
    for (uint32_t i = 0; i < s->desc.npledges; i++) print_script("p", i, &g_pledge[i]);
    for (uint32_t r = 0; r < s->desc.nremedies; r++) print_script("r", r, &g_remedy[r]);
    printf("\n");
}

/* ---- the steps ---- */

static uint32_t stop(GeasCourseFrame* f, GeasStatus st) {
    f->status = st;
    return GEAS_COURSE_STOPPED;
}

static size_t item_nargs(const CourseShape* s, uint32_t item) {
    return item < s->desc.npledges ? s->pledges[item].nargs : 0;
}

static uint32_t step_call(const CourseShape* s, void* ctx, GeasCourseFrame* f, const CourseStep* p) {
    GeasValue args[3] = { int_val(f->step * 10), int_val(f->step * 10 + 1), int_val(2) };
    GeasValue out;
    memset(&out, 0, sizeof(out));
    GeasStatus st = geas_course_call(ctx, f, p->item, args, item_nargs(s, p->item), &out);
    printf("  step %u call %u: %d", f->step, p->item, st);
    dc_print_value(st == GEAS_OK ? &out : NULL);
    printf(" at %lld\n", dc_now());
    if (st != GEAS_OK) return stop(f, st);
    f->slots[f->step * DC_STEP_SLOTS] = out;
    if (p->is_question && out.ty == GEAS_TY_RESULT && out.tag) return GEAS_COURSE_DONE;
    return ADVANCE;
}

static uint32_t step_together(const CourseShape* s, void* ctx, GeasCourseFrame* f, const CourseStep* p) {
    GeasValue args[DC_PARTS][2];
    GeasCourseCall calls[DC_PARTS];
    GeasValue outs[DC_PARTS];
    memset(outs, 0, sizeof(outs));
    for (uint32_t i = 0; i < p->nparts; i++) {
        args[i][0] = int_val(f->step * 10 + i);
        args[i][1] = int_val(i);
        calls[i] = (GeasCourseCall){ p->parts[i], args[i], item_nargs(s, p->parts[i]) };
    }
    uint32_t ready = 7;
    GeasStatus st = geas_course_together(ctx, f, calls, p->nparts, &ready, outs);
    printf("  step %u together %u: %d ready %u", f->step, p->nparts, st, ready);
    for (uint32_t i = 0; st == GEAS_OK && ready == GEAS_COURSE_READY && i < p->nparts; i++) dc_print_value(&outs[i]);
    printf(" at %lld\n", dc_now());
    if (st != GEAS_OK) return stop(f, st);
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    for (uint32_t i = 0; i < p->nparts; i++) f->slots[f->step * DC_STEP_SLOTS + i] = outs[i];
    return ADVANCE;
}

static uint32_t step_select(void* ctx, GeasCourseFrame* f, const CourseStep* p) {
    GeasCourseArm arms[DC_PARTS];
    for (uint32_t i = 0; i < p->nparts; i++) {
        arms[i] = (GeasCourseArm){ p->is_timeout[i], p->parts[i], p->part_ms[i] };
    }
    uint32_t ready = 7;
    uint32_t chosen = 9;
    GeasValue payload;
    memset(&payload, 0, sizeof(payload));
    GeasStatus st = geas_course_select(ctx, f, arms, p->nparts, &ready, &chosen, &payload);
    printf("  step %u select %u: %d ready %u chosen %u", f->step, p->nparts, st, ready, chosen);
    if (st == GEAS_OK && ready == GEAS_COURSE_READY) dc_print_value(&payload);
    printf(" due %" PRId64 " at %lld\n", f->wait_due_ms, dc_now());
    if (st != GEAS_OK) return stop(f, st);
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    f->slots[f->step * DC_STEP_SLOTS] = int_val(chosen);
    f->slots[f->step * DC_STEP_SLOTS + 1] = payload;
    return ADVANCE;
}

static uint32_t step_wait(void* ctx, GeasCourseFrame* f, const CourseStep* p) {
    uint32_t ready = 7;
    GeasValue out;
    memset(&out, 0, sizeof(out));
    GeasStatus st = p->kind == DC_SLEEP
        ? geas_course_sleep(ctx, f, p->ms, &ready)
        : geas_course_await(ctx, f, p->item, p->has_within, p->ms, &ready, &out);
    printf("  step %u %s %u within %d: %d ready %u", f->step, p->kind == DC_SLEEP ? "sleep" : "await",
           p->item, p->has_within, st, ready);
    if (st == GEAS_OK && ready == GEAS_COURSE_READY && p->kind == DC_AWAIT) dc_print_value(&out);
    printf(" due %" PRId64 " at %lld\n", f->wait_due_ms, dc_now());
    if (st != GEAS_OK) return stop(f, st);
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    if (p->kind == DC_AWAIT) f->slots[f->step * DC_STEP_SLOTS] = out;
    return ADVANCE;
}

/* Goes back to target until the step's own slot counted times passes */
static uint32_t step_loop(GeasCourseFrame* f, const CourseStep* p, uint32_t* next) {
    GeasValue* count = &f->slots[f->step * DC_STEP_SLOTS];
    int64_t passes = count->ty == GEAS_TY_INT ? count->as.i : 0;
    printf("  step %u loop to %u pass %" PRId64 " of %u\n", f->step, p->target, passes, p->times);
    if (passes >= (int64_t)p->times) return ADVANCE;
    *count = int_val(passes + 1);
    *next = p->target;
    return ADVANCE;
}

/* A call the runtime refuses before it runs anything, which stops the
 * course on the status it answered */
static uint32_t step_fault(void* ctx, GeasCourseFrame* f, const CourseStep* p) {
    GeasCourseFrame copy = *f;
    GeasValue out;
    memset(&out, 0, sizeof(out));
    GeasValue args[3] = { int_val(1), int_val(2), int_val(3) };
    uint32_t ready = 7;
    uint32_t chosen = 9;
    GeasStatus st;
    switch (p->item) {
    case 0: st = geas_course_call(ctx, f, 99, args, 0, &out); break;
    case 1: st = geas_course_call(ctx, f, p->parts[0], args, 3, &out); break;
    case 2: st = geas_course_await(ctx, f, p->parts[0], 0, 0, &ready, &out); break;
    case 3: st = geas_course_together(ctx, f, NULL, 0, &ready, &out); break;
    case 4: st = geas_course_select(ctx, f, NULL, 0, &ready, &chosen, &out); break;
    case 5: st = geas_course_sleep(ctx, &copy, 10, &ready); break;
    case 6: st = geas_course_call(ctx, f, p->parts[0], NULL, 2, &out); break;
    case 8: st = geas_course_fork(ctx, f, NULL, 0, &ready, &chosen); break;
    default: st = geas_course_sleep(ctx, f, 10, NULL); break;
    }
    printf("  step %u fault %u: %d ready %u\n", f->step, p->item, st, ready);
    return stop(f, st == GEAS_OK ? GEAS_ERR_NAME : st);
}

static uint32_t run_step(const CourseShape* s, void* ctx, GeasCourseFrame* f, uint32_t* next) {
    const CourseStep* p = &s->steps[f->step];
    switch (p->kind) {
    case DC_CALL: return step_call(s, ctx, f, p);
    case DC_TOGETHER: return step_together(s, ctx, f, p);
    case DC_SELECT: return step_select(ctx, f, p);
    case DC_SLEEP:
    case DC_AWAIT: return step_wait(ctx, f, p);
    case DC_LOOP: return step_loop(f, p, next);
    case DC_FORK: return dc_step_fork(s, ctx, f, p, next);
    case DC_NOW:
        printf("  step %u now %" PRId64 " none %" PRId64 "\n", f->step, geas_course_now(ctx),
               geas_course_now(NULL));
        return ADVANCE;
    case DC_HALT:
        printf("  step %u halt %u\n", f->step, p->status);
        if (p->status == 0) return 7;
        return stop(f, (GeasStatus)p->status);
    default: return step_fault(ctx, f, p);
    }
}

static uint32_t course_run(const CourseShape* s, void* ctx, GeasCourseFrame* f) {
    dc_note();
    dc_seen(ctx);
    printf("  course %s enter step %u of %u slots %u\n", s->name, f->step, s->nsteps, f->nslots);
    if (f->step > s->nsteps || f->nslots < s->nsteps * DC_STEP_SLOTS) return stop(f, GEAS_ERR_STATE);
    for (;;) {
        if (f->step == s->nsteps) {
            printf("  course %s done\n", s->name);
            return GEAS_COURSE_DONE;
        }
        dc_inside_fire(DC_AT_STEP, ctx);
        uint32_t next = f->step + 1;
        uint32_t answer = run_step(s, ctx, f, &next);
        if (answer != ADVANCE) return answer;
        f->step = next;
        GeasStatus st = geas_course_checkpoint(ctx, f);
        if (st != GEAS_OK) {
            printf("  checkpoint %u: %d\n", next, st);
            return stop(f, st);
        }
    }
}

/* ---- the amended vows ---- */

/* Fills every slot the block left empty, or does what the shape's mode
 * says instead */
static GeasStatus vows_run(const CourseShape* s, void* ctx, const GeasValue* prior, size_t nprior,
                           GeasValue* vows, size_t nvows) {
    (void)ctx;
    printf("  vows_fn %s prior %zu:", s->name, nprior);
    for (size_t i = 0; i < nprior; i++) dc_print_value(&prior[i]);
    printf(" now %zu:", nvows);
    for (size_t j = 0; j < nvows; j++) dc_print_value(&vows[j]);
    printf(" mode %d\n", s->amend.vows_mode);
    if (s->amend.vows_mode == 1) return GEAS_ERR_NAME;
    if (s->amend.vows_mode == 3) return GEAS_OK;
    for (size_t j = 0; j < nvows; j++) {
        if (vows[j].ty != GEAS_TY_UNIT) continue;
        vows[j] = s->vows[j].ty == GEAS_TY_STRING ? str_val("amended") : int_val(900 + (int64_t)j);
        if (s->amend.vows_mode == 2) vows[j] = int_val(1), vows[j].ty = GEAS_TY_BOOL;
    }
    return GEAS_OK;
}

/* ---- the thunks bound to a shape ---- */

#define BOUND(k) \
    static uint32_t course_##k(void* ctx, GeasCourseFrame* f) { \
        return course_run(g_bound[k], ctx, f); \
    } \
    static GeasStatus vows_##k(void* ctx, const GeasValue* p, size_t np, GeasValue* v, size_t nv) { \
        return vows_run(g_bound[k], ctx, p, np, v, nv); \
    }
BOUND(0) BOUND(1) BOUND(2) BOUND(3) BOUND(4) BOUND(5) BOUND(6) BOUND(7)
BOUND(8) BOUND(9) BOUND(10) BOUND(11) BOUND(12) BOUND(13) BOUND(14) BOUND(15)
BOUND(16) BOUND(17) BOUND(18) BOUND(19) BOUND(20) BOUND(21) BOUND(22) BOUND(23)
BOUND(24) BOUND(25) BOUND(26) BOUND(27) BOUND(28) BOUND(29) BOUND(30) BOUND(31)
BOUND(32) BOUND(33) BOUND(34) BOUND(35) BOUND(36) BOUND(37) BOUND(38) BOUND(39)
BOUND(40) BOUND(41) BOUND(42) BOUND(43) BOUND(44) BOUND(45) BOUND(46) BOUND(47)

#define ROW(k) course_##k##0, course_##k##1, course_##k##2, course_##k##3, course_##k##4, \
               course_##k##5, course_##k##6, course_##k##7, course_##k##8, course_##k##9
#define VROW(k) vows_##k##0, vows_##k##1, vows_##k##2, vows_##k##3, vows_##k##4, \
                vows_##k##5, vows_##k##6, vows_##k##7, vows_##k##8, vows_##k##9

static const GeasCourseFn k_courses[DC_BOUND] = {
    course_0, course_1, course_2, course_3, course_4, course_5, course_6, course_7, course_8,
    course_9, ROW(1), ROW(2), ROW(3), course_40, course_41, course_42, course_43, course_44,
    course_45, course_46, course_47,
};
static const GeasAmendVowsFn k_vows[DC_BOUND] = {
    vows_0, vows_1, vows_2, vows_3, vows_4, vows_5, vows_6, vows_7, vows_8,
    vows_9, VROW(1), VROW(2), VROW(3), vows_40, vows_41, vows_42, vows_43, vows_44,
    vows_45, vows_46, vows_47,
};

/* The slot a shape's thunks read it from, one for each shape of the run */
uint32_t dc_bind_index(const CourseShape* s) {
    for (uint32_t k = 0; k < g_nbound; k++) {
        if (g_bound[k] == s) return k;
    }
    if (g_nbound >= DC_BOUND) return 0;
    g_bound[g_nbound] = s;
    return g_nbound++;
}

const CourseShape* dc_bound(uint32_t k) {
    return k < g_nbound ? g_bound[k] : NULL;
}

GeasCourseFn dc_bind_course(const CourseShape* s) {
    return k_courses[dc_bind_index(s)];
}

GeasAmendVowsFn dc_bind_vows(const CourseShape* s) {
    return k_vows[dc_bind_index(s)];
}
