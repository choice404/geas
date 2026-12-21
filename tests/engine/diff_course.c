/* diff_course: random contracts with a course through the public surface
 * alone, on a clock the walk moves by hand. The shapes (diff_courseshape.c)
 * carry a course of calls, togethers, selects, sleeps, awaits, loops, and
 * stops over pledges with terms, retries, and remedies, and the course
 * function (diff_coursefn.c) prints every operation it polls. Each instance
 * takes a random walk over the ops of diff_coursewalk.c: signals early,
 * late, and malformed, clock steps with instance and runtime ticks, every
 * course_info and course_wait read, the partial surface, cancel requests,
 * breaks, host fulfillments the course refuses, and calls armed for the
 * inside of a body, a wait, a remedy, or a step. One host thread and one
 * worker, every op settled before the next (diff_coursehost.c), so the walk
 * is fixed and its output must be the recorded bytes, tests/engine/golden.
 *
 * With a store path the run goes on to the park segment, whose walks draw
 * the park ops of diff_coursepark.c beside the plain ones and print the row
 * after each, and to the amend segment: version 1 of a shape, with a course
 * or without, is signed on one runtime, walked, and parked one of five
 * ways, and a second runtime that registers version 2 with its amends block
 * (diff_courseamend.c) resumes or claims the row, parks what it built under
 * a key of its own so every mapped column is printed, and walks it to the
 * end. The path is a file of this run alone, so no two runs share a row.
 * The run of seed 0 with a store goes on to the scripted walks of a
 * contract whose lanes wait (diff_courselanewait.c).
 *
 *   diff_course [cases] [seed] [store] */
#include "cross.h"
#include "diff_course.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { COURSE_SHAPES = 8, AMEND_SHAPES = 12, MAX_OPS = 24, PARK_OPS = 20, AMEND_OPS = 10,
       AFTER_OPS = 8, DRIVE_ROUNDS = 3 };

static CourseHost g_first;
static CourseHost g_second;
static CourseShape g_shapes[COURSE_SHAPES];
static CourseShape g_prior[AMEND_SHAPES];
static CourseShape g_next[AMEND_SHAPES];

static void run_case(uint32_t n) {
    CourseWalk w = { .host = &g_first, .s = &g_shapes[dc_below(COURSE_SHAPES)] };
    if (dc_sign(&w, n, "case") != GEAS_OK) return;
    dc_walk(&w, MAX_OPS);
    if (w.c && dc_chance(50)) dc_drive(&w, DRIVE_ROUNDS);
    dc_close(&w);
}

/* One instance through the park ops, under a key of its own */
static void run_park_case(uint32_t n, const char* dsn) {
    CourseWalk w = { .host = &g_first, .s = &g_shapes[dc_below(COURSE_SHAPES)], .dsn = dsn };
    snprintf(w.key, sizeof(w.key), "p%u", n);
    if (dc_sign(&w, n, "park case") != GEAS_OK) return;
    dc_park_walk(&w, PARK_OPS);
    if (w.c && dc_chance(40)) dc_drive(&w, DRIVE_ROUNDS);
    dc_close(&w);
    dc_row(&w);
}

/* The amended instance parked under a key of its own, so the row prints
 * every column the block mapped */
static void park_copy(CourseWalk* w, uint32_t n) {
    CourseWalk copy = *w;
    snprintf(copy.key, sizeof(copy.key), "b%u", n);
    printf("copy park %d\n", geas_instance_park(w->c, copy.dsn, copy.key));
    dc_row(&copy);
}

/* Version 1 parked on the first runtime, version 2 taken on the second */
static void run_amend_case(uint32_t n, const char* dsn) {
    static const uint32_t k_ends[] = { DC_END_HANDOFF, DC_END_ARMED_RELEASE, DC_END_WAIT_PARK,
                                       DC_END_PARK_BREAK, DC_END_PASS_PARK };
    uint32_t k = dc_below(AMEND_SHAPES);
    CourseWalk w = { .host = &g_first, .s = &g_prior[k], .dsn = dsn };
    snprintf(w.key, sizeof(w.key), "a%u", n);
    if (dc_sign(&w, n, "amend case") != GEAS_OK) return;
    dc_park_walk(&w, AMEND_OPS);
    dc_end(&w, k_ends[dc_below(5)]);
    CourseWalk next = { .host = &g_second, .s = &g_next[k], .dsn = dsn };
    snprintf(next.key, sizeof(next.key), "a%u", n);
    if (dc_chance(30)) dc_clock_move((long long)dc_below(40) * 10);
    dc_rescript();
    dc_print_scripts(next.s);
    GeasStatus st = dc_take(&next, &g_second, next.s, dc_chance(50), &next.c);
    dc_row(&next);
    if (st != GEAS_OK || !next.c) return;
    dc_op_info(&next);
    dc_op_partial(&next);
    park_copy(&next, n);
    dc_park_walk(&next, AFTER_OPS);
    if (next.c) dc_drive(&next, DRIVE_ROUNDS);
    dc_close(&next);
    dc_row(&next);
}

static void null_probes(void) {
    GeasCourseInfo info = { .size = sizeof(info) };
    GeasCourseFrame frame;
    memset(&frame, 0, sizeof(frame));
    uint32_t ready = 0;
    uint32_t chosen = 0;
    GeasValue out;
    memset(&out, 0, sizeof(out));
    printf("null %d %d %d %d %d %d %d %d %lld %u\n", geas_course_info(NULL, &info),
           geas_course_wait(NULL, 0, &info), geas_course_info(g_first.drain, NULL),
           geas_course_call(NULL, &frame, 0, NULL, 0, &out),
           geas_course_await(NULL, &frame, 0, 0, 0, &ready, &out),
           geas_course_sleep(NULL, &frame, 1, &ready),
           geas_course_select(NULL, &frame, NULL, 0, &ready, &chosen, &out),
           geas_course_together(NULL, &frame, NULL, 0, &ready, &out),
           (long long)geas_course_now(NULL), geas_contract_amended_from(NULL));
    GeasCourseLane lane = { NULL, 0, 0 };
    GeasCourseLaneInfo lane_info = { .size = sizeof(lane_info) };
    uint32_t fired = 0;
    printf("null fork %d %d %d %d | lane info %d %d %d\n",
           geas_course_fork(NULL, &frame, &lane, 1, &ready, &fired),
           geas_course_fork(g_first.drain, NULL, &lane, 1, &ready, &fired),
           geas_course_fork(g_first.drain, &frame, &lane, 1, NULL, &fired),
           geas_course_fork(g_first.drain, &frame, &lane, 1, &ready, NULL),
           geas_course_lane_info(NULL, 0, &lane_info), geas_course_lane_info(g_first.drain, 0, NULL),
           geas_course_lane_info(g_first.drain, 0, &lane_info));
    printf("no course %d %d state %u | host %d %d %d\n", geas_course_info(g_first.drain, &info),
           geas_course_wait(g_first.drain, -1, &info), info.state,
           geas_course_sleep(g_first.drain, &frame, 1, &ready),
           geas_course_checkpoint(g_first.drain, &frame),
           geas_course_fork(g_first.drain, &frame, &lane, 1, &ready, &fired));
}

/* Every shape of the run is drawn before either runtime registers one, so
 * a run with a store and one without draw the same walks */
static int start(void) {
    if (!dc_start(&g_first)) return 0;
    for (uint32_t k = 0; k < COURSE_SHAPES; k++) dc_gen_shape(&g_shapes[k], "Course", k, 1);
    for (uint32_t k = 0; k < AMEND_SHAPES; k++) {
        dc_gen_shape(&g_prior[k], "Amend", k, k % 4 != 3);
        dc_gen_amended(&g_next[k], &g_prior[k], k);
    }
    for (uint32_t k = 0; k < COURSE_SHAPES; k++) dc_register(g_first.rt, &g_shapes[k]);
    for (uint32_t k = 0; k < AMEND_SHAPES; k++) dc_register(g_first.rt, &g_prior[k]);
    dc_lane_wait_register(g_first.rt);
    if (!dc_ready(&g_first) || !dc_start(&g_second)) return 0;
    for (uint32_t k = 0; k < AMEND_SHAPES; k++) dc_register(g_second.rt, &g_next[k]);
    return dc_ready(&g_second);
}

int main(int argc, char** argv) {
    uint32_t cases = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 10) : 200;
    uint64_t seed = argc > 2 ? strtoull(argv[2], NULL, 10) : 0;
    const char* dsn = argc > 3 ? argv[3] : NULL;
    dc_seed(seed);
    if (!start()) return 2;
    null_probes();
    for (uint32_t i = 0; i < cases; i++) run_case(i);
    for (uint32_t i = 0; dsn && i < cases / 2; i++) run_park_case(i, dsn);
    for (uint32_t i = 0; dsn && i < cases / 2; i++) run_amend_case(i, dsn);
    if (dsn && seed == 0) dc_lane_wait_walks(&g_first, dsn);
    dc_stop(&g_second);
    dc_stop(&g_first);
    printf("done\n");
    if (dsn) cross_dump_rows(dsn);
    return 0;
}
