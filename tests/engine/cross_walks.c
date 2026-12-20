/* cross_walks: contracts with a course, and rows an amends block takes
 * up, parked by one engine and stood back up by the other. The shapes, the
 * course function, and the ops are diff_course's (diff_courseshape.c,
 * diff_coursefn.c, diff_coursewalk.c, diff_coursepark.c), drawn from the
 * seed alone, so every run of one seed registers the same contracts.
 *
 * The course park run signs a seeded course contract for each case, walks
 * it through the plain ops and the park ops, and ends it one of seven ways,
 * so the rows it leaves catch a course waiting at a select, an await, or a
 * sleep, at a step an armed autopark wrote at its checkpoint and no break
 * wrote over, cut by a release, inside a call's retry wait, with a together
 * in flight, ended, and under a Remedying or Broken contract. One case in
 * five arms a park for the first retry wait and, when it fired, ends at
 * once, so the row stays the one written from inside the wait. The course
 * resume run takes every
 * key by resume, its value spelling, or claim, with a second claim that
 * finds nothing, walks the instance on, drives its signals and its clock
 * until the course ends, and ends it again. The amend runs do the same over
 * two versions of each contract: the park run registers version 1, with a
 * course or without, and the resume run registers version 2 with its amends
 * block, takes each row through it, and parks what it built under a second
 * key so every mapped column is printed. All four print every status, every
 * event, every course step, and then every row the store holds.
 *
 *   cross_flow courses-park|courses-resume|amend-park|amend-resume STORE CASES SEED */
#include "cross.h"
#include "cross_flow.h"
#include "diff_course.h"

#include <stdio.h>
#include <string.h>

enum { COURSE_SHAPES = 8, AMEND_SHAPES = 12, WALK_OPS = 14, AFTER_OPS = 6, DRIVE_ROUNDS = 4,
       MAX_CASES = 4096, TAKE_TRIES = 3, WAIT_PERCENT = 20 };

/* The streams the two walks draw from once the shapes are made */
static const uint64_t k_park_stream = 0x434F555200000000ull;
static const uint64_t k_resume_stream = 0x434F555201000000ull;

static CourseHost g_host;
static CourseShape g_shapes[COURSE_SHAPES];
static CourseShape g_prior[AMEND_SHAPES];
static CourseShape g_next[AMEND_SHAPES];
static long long g_clock[MAX_CASES];

/* Every shape is drawn whichever set the run registers, so the four modes
 * of one seed agree on all of them */
static int start(uint64_t seed, int is_amend, int is_park) {
    dc_seed(seed);
    if (!dc_start(&g_host)) return 0;
    for (uint32_t k = 0; k < COURSE_SHAPES; k++) dc_gen_shape(&g_shapes[k], "Course", k, 1);
    for (uint32_t k = 0; k < AMEND_SHAPES; k++) {
        dc_gen_shape(&g_prior[k], "Amend", k, k % 4 != 3);
        dc_gen_amended(&g_next[k], &g_prior[k], k);
    }
    for (uint32_t k = 0; !is_amend && k < COURSE_SHAPES; k++) dc_register(g_host.rt, &g_shapes[k]);
    for (uint32_t k = 0; is_amend && k < AMEND_SHAPES; k++) {
        dc_register(g_host.rt, is_park ? &g_prior[k] : &g_next[k]);
    }
    if (!dc_ready(&g_host)) return 0;
    dc_seed(seed ^ (is_park ? k_park_stream : k_resume_stream) ^ (is_amend ? 0xA : 0));
    return 1;
}

static CourseWalk case_walk(uint32_t n, const CourseShape* s, const char* dsn) {
    CourseWalk w = { .host = &g_host, .s = s, .dsn = dsn };
    snprintf(w.key, sizeof(w.key), "k%04u", n);
    return w;
}

static void park_case(uint32_t n, const CourseShape* s, const char* dsn) {
    CourseWalk w = case_walk(n, s, dsn);
    g_clock[n] = dc_now();
    w.is_wait_park = dc_chance(WAIT_PERCENT);
    if (dc_sign(&w, n, "case") != GEAS_OK) return;
    /* A park that fired from the first retry wait is the row this case
     * leaves: the break that ends it writes none */
    int is_left = w.is_wait_park && !dc_inside_pending();
    if (is_left) printf("left in the wait\n");
    else dc_park_walk(&w, WALK_OPS);
    dc_end(&w, is_left ? DC_END_BREAK : dc_below(DC_END_WAYS));
    g_clock[n] = dc_now();
}

/* A second claim took a row the first instance parked back from inside
 * its course: that instance is broken and freed, its events printed as
 * beside */
static void end_second(CourseWalk* w, GeasContract* second) {
    dc_beside(second);
    GeasStatus st = geas_contract_break(second);
    dc_settle(w->host, second);
    printf(" second break %d state %d", st, geas_contract_state(second));
    dc_forget(second);
    printf(" free %d\n", geas_contract_free(second));
    dc_settle(w->host, w->c);
}

/* Takes the key, again after a wrong expected hash left the row there, and
 * after a claim once more to find it gone */
static void take_case(CourseWalk* w) {
    int is_claim = dc_chance(55);
    GeasStatus st = GEAS_ERR_VERSION;
    for (int i = 0; i < TAKE_TRIES && st == GEAS_ERR_VERSION; i++) st = dc_take(w, w->host, w->s, is_claim, &w->c);
    if (st != GEAS_OK || !w->c || !is_claim) return;
    GeasContract* again = NULL;
    dc_beside(NULL);
    printf("claim again\n");
    st = geas_instance_claim(w->host->rt, w->dsn, w->key, 0, &again);
    dc_settle(w->host, again);
    printf(" claim again: %d fresh %d\n", st, again != NULL);
    if (again) end_second(w, again);
}

/* The amended instance parked under a key of its own */
static void park_copy(CourseWalk* w, uint32_t n) {
    CourseWalk copy = *w;
    snprintf(copy.key, sizeof(copy.key), "m%04u", n);
    printf("copy park %d\n", geas_instance_park(w->c, copy.dsn, copy.key));
    dc_row(&copy);
}

static void resume_case(uint32_t n, const CourseShape* s, const char* dsn, int is_amend) {
    static const long long k_ahead[] = { 0, 0, 10, 40, 150, 600, 3000, -30 };
    CourseWalk w = case_walk(n, s, dsn);
    dc_clock_set(g_clock[n] + k_ahead[dc_below(8)]);
    printf("case %u key %s parked at %lld now %lld\n", n, w.key, g_clock[n], dc_now());
    dc_rescript();
    dc_print_scripts(s);
    take_case(&w);
    dc_row(&w);
    if (!w.c) return;
    dc_op_info(&w);
    dc_op_partial(&w);
    if (is_amend) park_copy(&w, n);
    dc_park_walk(&w, AFTER_OPS);
    if (w.c) dc_drive(&w, DRIVE_ROUNDS);
    dc_end(&w, dc_below(DC_END_WAYS));
}

int cross_walks(const char* mode, const char* dsn, uint32_t cases, uint64_t seed) {
    int is_amend = strncmp(mode, "amend-", 6) == 0;
    int is_park = strstr(mode, "-park") != NULL;
    if (cases > MAX_CASES) cases = MAX_CASES;
    for (uint32_t i = 0; i < cases; i++) g_clock[i] = 1000;
    if (!is_park && cross_clock_read(dsn, g_clock, cases)) return 2;
    if (!start(seed, is_amend, is_park)) return 2;
    for (uint32_t i = 0; i < cases; i++) {
        const CourseShape* s = is_amend ? (is_park ? &g_prior[i % AMEND_SHAPES] : &g_next[i % AMEND_SHAPES])
                                        : &g_shapes[i % COURSE_SHAPES];
        if (is_park) park_case(i, s, dsn);
        else resume_case(i, s, dsn, is_amend);
    }
    dc_stop(&g_host);
    printf("done\n");
    if (is_park && cross_clock_write(dsn, g_clock, cases)) return 2;
    return cross_dump_rows(dsn) < 0 ? 2 : 0;
}
