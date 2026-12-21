/* diff_courselane: the lanes of a course shape's fork, in the shape the
 * compiler emits a branch of a together block. The fork step names one
 * function per lane, with the first and last step its checkpoints record;
 * a lane entered at step 0 stores its first step and checkpoints before it,
 * a lane entered again at a saved step runs that step again, and a lane of
 * no steps reads the clock into the fork's own slot and ends. A lane step
 * calls a pledge, a ? on its Err firing the lane, reads the clock, awaits a
 * signal, sleeps, or selects on the lane's own frame and answers SUSPENDED
 * while the wait has to wait, stops on a status or on an answer no lane
 * gives, SUSPENDED with no wait behind it among them, or makes a call off
 * the lane's own rules. Every lane prints where it entered, each step what
 * it answered, and how the lane ended; the fork step prints what the poll
 * answered */
#include "diff_course.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

/* Set while a lane's call runs, the one worker making it */
static atomic_int g_lane_calling;

int dc_lane_calling(void) {
    return atomic_load(&g_lane_calling);
}

static GeasValue int_val(int64_t i) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_INT;
    v.as.i = i;
    return v;
}

static uint32_t stop(GeasCourseFrame* f, GeasStatus st) {
    f->status = st;
    return GEAS_COURSE_STOPPED;
}

/* The first and last step of lane j, 0 and 0 for a lane of none */
static uint32_t lane_range(const CourseShape* s, uint32_t j, uint32_t* first, uint32_t* last) {
    const CourseStep* fork = &s->steps[s->fork_at - 1];
    uint32_t g = s->fork_at;
    for (uint32_t i = 0; i < j; i++) g += fork->parts[i];
    uint32_t len = fork->parts[j];
    *first = len ? g : 0;
    *last = len ? g + len - 1 : 0;
    return len;
}

/* ---- the reads ---- */

void dc_print_lanes(GeasContract* c) {
    printf(" lanes");
    for (uint32_t j = 0; j <= DC_PARTS; j++) {
        GeasCourseLaneInfo info = { .size = sizeof(info) };
        GeasStatus st = geas_course_lane_info(c, j, &info);
        if (st != GEAS_OK) {
            printf(" %d", st);
            return;
        }
        printf(" %u:%u:%u", info.state, info.step, info.status);
    }
}

/* ---- the calls off a lane's rules ---- */

static GeasStatus lane_fault(const CourseShape* s, void* ctx, GeasCourseFrame* f, const CourseStep* p) {
    GeasCourseFrame copy = *f;
    GeasValue out;
    memset(&out, 0, sizeof(out));
    uint32_t ready = 7;
    uint32_t chosen = 9;
    GeasCourseArm arm = { 1, 0, 30 };
    GeasCourseCall call = { p->parts[0], NULL, 0 };
    GeasCourseLane lane = { dc_bind_lane(s, 0), 0, 0 };
    GeasCourseInfo info = { .size = sizeof(info) };
    switch (p->item) {
    case 0: return geas_course_await(ctx, f, p->parts[0], 0, 0, &ready, &out);
    case 1: return geas_course_sleep(ctx, f, 10, &ready);
    case 2: return geas_course_select(ctx, f, &arm, 1, &ready, &chosen, &out);
    case 3: return geas_course_together(ctx, f, &call, 1, &ready, &out);
    case 4: return geas_course_fork(ctx, f, &lane, 1, &ready, &chosen);
    case 5: return geas_course_wait(ctx, 0, &info);
    case 6: return geas_course_call(ctx, f, 99, NULL, 0, &out);
    default: return geas_course_call(ctx, &copy, p->parts[0], NULL, 0, &out);
    }
}

/* ---- the waits of a lane ---- */

static uint32_t lane_select(uint32_t j, void* ctx, GeasCourseFrame* f, const CourseStep* p) {
    GeasCourseArm arms[DC_PARTS];
    for (uint32_t i = 0; i < p->nparts; i++) {
        arms[i] = (GeasCourseArm){ p->is_timeout[i], p->parts[i], p->part_ms[i] };
    }
    uint32_t ready = 7;
    uint32_t chosen = 9;
    GeasValue payload;
    memset(&payload, 0, sizeof(payload));
    GeasStatus st = geas_course_select(ctx, f, arms, p->nparts, &ready, &chosen, &payload);
    printf("  lane %u step %u select %u: %d ready %u chosen %u", j, f->step, p->nparts, st, ready,
           chosen);
    if (st == GEAS_OK && ready == GEAS_COURSE_READY) dc_print_value(&payload);
    printf(" due %" PRId64 " wait %u at %lld\n", f->wait_due_ms, f->wait_step, dc_now());
    if (st != GEAS_OK) return stop(f, st);
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    f->slots[f->step * DC_STEP_SLOTS] = int_val(chosen);
    f->slots[f->step * DC_STEP_SLOTS + 1] = payload;
    return DC_ADVANCE;
}

static uint32_t lane_wait(uint32_t j, void* ctx, GeasCourseFrame* f, const CourseStep* p) {
    uint32_t ready = 7;
    GeasValue out;
    memset(&out, 0, sizeof(out));
    int is_sleep = p->kind == DC_SLEEP;
    GeasStatus st = is_sleep ? geas_course_sleep(ctx, f, p->ms, &ready)
                             : geas_course_await(ctx, f, p->item, p->has_within, p->ms, &ready, &out);
    printf("  lane %u step %u %s %u within %d: %d ready %u", j, f->step, is_sleep ? "sleep" : "await",
           p->item, p->has_within, st, ready);
    if (st == GEAS_OK && ready == GEAS_COURSE_READY && !is_sleep) dc_print_value(&out);
    printf(" due %" PRId64 " wait %u at %lld\n", f->wait_due_ms, f->wait_step, dc_now());
    if (st != GEAS_OK) return stop(f, st);
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    if (!is_sleep) f->slots[f->step * DC_STEP_SLOTS] = out;
    return DC_ADVANCE;
}

/* ---- one lane step ---- */

static size_t item_nargs(const CourseShape* s, uint32_t item) {
    return item < s->desc.npledges ? s->pledges[item].nargs : 0;
}

static uint32_t lane_call(const CourseShape* s, uint32_t j, void* ctx, GeasCourseFrame* f,
                          const CourseStep* p) {
    GeasValue args[3] = { int_val(f->step * 10), int_val(f->step * 10 + 1), int_val(2) };
    GeasValue out;
    memset(&out, 0, sizeof(out));
    atomic_store(&g_lane_calling, 1);
    GeasStatus st = geas_course_call(ctx, f, p->item, args, item_nargs(s, p->item), &out);
    atomic_store(&g_lane_calling, 0);
    printf("  lane %u step %u call %u: %d", j, f->step, p->item, st);
    dc_print_value(st == GEAS_OK ? &out : NULL);
    printf(" at %lld\n", dc_now());
    if (st != GEAS_OK) return stop(f, st);
    f->slots[f->step * DC_STEP_SLOTS] = out;
    if (p->is_question && out.ty == GEAS_TY_RESULT && out.tag) return GEAS_COURSE_FIRED;
    return DC_ADVANCE;
}

static uint32_t lane_step(const CourseShape* s, uint32_t j, void* ctx, GeasCourseFrame* f,
                          const CourseStep* p) {
    if (p->kind == DC_CALL) return lane_call(s, j, ctx, f, p);
    if (p->kind == DC_SELECT) return lane_select(j, ctx, f, p);
    if (p->kind == DC_SLEEP || p->kind == DC_AWAIT) return lane_wait(j, ctx, f, p);
    if (p->kind == DC_NOW) {
        f->slots[f->step * DC_STEP_SLOTS] = int_val(geas_course_now(ctx));
        printf("  lane %u step %u now %lld\n", j, f->step, (long long)geas_course_now(ctx));
        return DC_ADVANCE;
    }
    if (p->kind == DC_HALT) {
        printf("  lane %u step %u halt %u.%u\n", j, f->step, p->status, p->item);
        if (p->status == 0) return p->item ? GEAS_COURSE_SUSPENDED : 7;
        return stop(f, (GeasStatus)p->status);
    }
    GeasStatus st = lane_fault(s, ctx, f, p);
    printf("  lane %u step %u fault %u: %d\n", j, f->step, p->item, st);
    return stop(f, st == GEAS_OK ? GEAS_ERR_NAME : st);
}

/* ---- the lane function ---- */

/* A lane of no steps reads the clock into the fork step's slot for it */
static uint32_t lane_bare(const CourseShape* s, uint32_t j, void* ctx, GeasCourseFrame* f) {
    int64_t now = geas_course_now(ctx);
    f->slots[(s->fork_at - 1) * DC_STEP_SLOTS + j] = int_val(now);
    printf("  lane %u bare now %" PRId64 "\n", j, now);
    return GEAS_COURSE_DONE;
}

static uint32_t lane_steps(const CourseShape* s, uint32_t j, void* ctx, GeasCourseFrame* f,
                           uint32_t first, uint32_t last) {
    int is_again = f->step != 0;
    for (uint32_t g = is_again ? f->step : first; g <= last; g++) {
        if (!is_again) {
            f->step = g;
            GeasStatus st = geas_course_checkpoint(ctx, f);
            if (st != GEAS_OK) {
                printf("  lane %u checkpoint %u: %d\n", j, g, st);
                return stop(f, st);
            }
        }
        is_again = 0;
        dc_inside_fire(DC_AT_STEP, ctx);
        dc_inside_fire(DC_AT_LANE, ctx);
        uint32_t answer = lane_step(s, j, ctx, f, &s->steps[g]);
        if (answer != DC_ADVANCE) return answer;
    }
    return GEAS_COURSE_DONE;
}

static uint32_t lane_run(uint32_t k, uint32_t j, void* ctx, GeasCourseFrame* f) {
    const CourseShape* s = dc_bound(k);
    dc_note();
    dc_seen(ctx);
    if (!s || !s->fork_at) return stop(f, GEAS_ERR_STATE);
    uint32_t first = 0;
    uint32_t last = 0;
    uint32_t len = lane_range(s, j, &first, &last);
    printf("  lane %u of %s enter step %u slots %u\n", j, s->name, f->step, f->nslots);
    uint32_t answer;
    if (f->step != 0 && (len == 0 || f->step < first || f->step > last)) answer = stop(f, GEAS_ERR_STATE);
    else if (len == 0) answer = lane_bare(s, j, ctx, f);
    else answer = lane_steps(s, j, ctx, f, first, last);
    printf("  lane %u ends %u status %u\n", j, answer, answer == GEAS_COURSE_STOPPED ? f->status : 0);
    return answer;
}

/* ---- the fork step ---- */

uint32_t dc_step_fork(const CourseShape* s, void* ctx, GeasCourseFrame* f, const CourseStep* p,
                      uint32_t* next) {
    GeasCourseLane lanes[DC_PARTS];
    uint32_t end = f->step + 1;
    for (uint32_t j = 0; j < p->nparts; j++) {
        lanes[j].fn = dc_bind_lane(s, j);
        lane_range(s, j, &lanes[j].first_step, &lanes[j].last_step);
        end += p->parts[j];
    }
    uint32_t ready = 7;
    uint32_t fired = 9;
    GeasStatus st = geas_course_fork(ctx, f, lanes, p->nparts, &ready, &fired);
    printf("  step %u fork %u: %d ready %u fired %d at %lld\n", f->step, p->nparts, st, ready,
           fired == UINT32_MAX ? -1 : (int)fired, dc_now());
    if (st != GEAS_OK) return stop(f, st);
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    if (fired != UINT32_MAX) return GEAS_COURSE_DONE;
    *next = end;
    return DC_ADVANCE;
}

/* ---- the thunks bound to a shape and a lane ---- */

#define LANES(k) \
    static uint32_t lane_##k##_0(void* ctx, GeasCourseFrame* f) { return lane_run(k, 0, ctx, f); } \
    static uint32_t lane_##k##_1(void* ctx, GeasCourseFrame* f) { return lane_run(k, 1, ctx, f); } \
    static uint32_t lane_##k##_2(void* ctx, GeasCourseFrame* f) { return lane_run(k, 2, ctx, f); }
LANES(0) LANES(1) LANES(2) LANES(3) LANES(4) LANES(5) LANES(6) LANES(7)
LANES(8) LANES(9) LANES(10) LANES(11) LANES(12) LANES(13) LANES(14) LANES(15)
LANES(16) LANES(17) LANES(18) LANES(19) LANES(20) LANES(21) LANES(22) LANES(23)
LANES(24) LANES(25) LANES(26) LANES(27) LANES(28) LANES(29) LANES(30) LANES(31)
LANES(32) LANES(33) LANES(34) LANES(35) LANES(36) LANES(37) LANES(38) LANES(39)
LANES(40) LANES(41) LANES(42) LANES(43) LANES(44) LANES(45) LANES(46) LANES(47)

#define LANE_ROW(k) { lane_##k##_0, lane_##k##_1, lane_##k##_2 }
#define LANE_TEN(k) LANE_ROW(k##0), LANE_ROW(k##1), LANE_ROW(k##2), LANE_ROW(k##3), \
                    LANE_ROW(k##4), LANE_ROW(k##5), LANE_ROW(k##6), LANE_ROW(k##7), \
                    LANE_ROW(k##8), LANE_ROW(k##9)

static const GeasCourseFn k_lanes[DC_BOUND][DC_PARTS] = {
    LANE_ROW(0), LANE_ROW(1), LANE_ROW(2), LANE_ROW(3), LANE_ROW(4), LANE_ROW(5), LANE_ROW(6),
    LANE_ROW(7), LANE_ROW(8), LANE_ROW(9), LANE_TEN(1), LANE_TEN(2), LANE_TEN(3), LANE_ROW(40),
    LANE_ROW(41), LANE_ROW(42), LANE_ROW(43), LANE_ROW(44), LANE_ROW(45), LANE_ROW(46),
    LANE_ROW(47),
};

GeasCourseFn dc_bind_lane(const CourseShape* s, uint32_t j) {
    return k_lanes[dc_bind_index(s)][j % DC_PARTS];
}
