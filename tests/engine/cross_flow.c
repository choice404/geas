/* cross_flow: workflow instances parked and stood back up, through the
 * public surface alone. The park run signs seeded
 * random workflow contracts (diff_flowshape.c), walks each one through the
 * plain ops and the park ops (diff_flowwalk.c, diff_flowpark.c), and ends
 * it one of seven ways: the hand off, park then release; an armed autopark
 * and a release; an armed autopark and a break, which leaves the Broken
 * row; a park and then a break; a break alone; a park from inside the
 * remedy pass of the closing break, which leaves a Remedying row; or a
 * park from inside a retry wait, which leaves a saved retry. The resume
 * run draws the same contracts from the same seed, takes every key by
 * resume, its value spelling, or claim, with a second claim that finds
 * nothing, reads the state, the partial surface, and the remedies, walks
 * the instance on, and ends it the same seven ways. Both print every status and event and then
 * every row the store holds, read by SQLite alone, every column but gen.
 *
 * One host thread, one worker, and a clock moved by hand, so a run is a
 * fixed walk: a park of one seed prints the recorded text and leaves the
 * fixture's rows, and a row resumes the same whether the fixture holds it,
 * as the C build of 1.21.0 wrote it, or the run wrote it. The older run
 * copies a store with its rows in an older spelling, cross_rows.c, so every
 * version a runtime ever wrote is resumed. The course runs park one
 * contract with a course and take it, cross_course.c, and the courses and
 * amend runs walk seeded course contracts and amended rows the same way,
 * cross_walks.c,
 * and the fork runs park a course with its fork in flight, take it back,
 * and hold malformed version 6 rows to the same refusals, cross_fork.c and
 * cross_forkrow.c, and the same for a fork whose lanes rest at their
 * waits, cross_forkwait.c.
 *
 *   cross_flow park STORE CASES SEED
 *   cross_flow resume STORE CASES SEED
 *   cross_flow older SRC DST VERSION      4, 3, 2, or 1 for format 1
 *   cross_flow rows STORE                 every park row, gen aside
 *   cross_flow course-park STORE
 *   cross_flow course-take STORE
 *   cross_flow fork-park|fork-take|fork-rows STORE
 *   cross_flow wait-park|wait-take|wait-rows STORE
 *   cross_flow courses-park|courses-resume|amend-park|amend-resume STORE CASES SEED */
#include "cross.h"
#include "cross_flow.h"
#include "diff_flow.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WALK_OPS = 20, MAX_CASES = 4096, TAKE_TRIES = 3, WAIT_TRIES = 4 };

/* How a case ends */
enum { END_HANDOFF = 0, END_ARMED_RELEASE, END_ARMED_BREAK, END_PARK_BREAK, END_BREAK,
       END_PASS_PARK, END_WAIT_PARK, END_WAYS };

/* The streams the two walks draw from once the descriptors are made */
static const uint64_t k_park_stream = 0x5041524B00000000ull;
static const uint64_t k_resume_stream = 0x5245535500000000ull;

static GeasRuntime* g_rt;
static FlowShape g_shapes[FLOW_SHAPES];
static const char* g_dsn;
static long long g_clock[MAX_CASES];

static int start(uint64_t seed, uint64_t stream) {
    df_seed(seed);
    g_rt = df_start();
    if (!g_rt) return 0;
    for (uint32_t k = 0; k < FLOW_SHAPES; k++) df_gen_shape(g_rt, &g_shapes[k], k);
    printf("freeze %d\n", geas_runtime_freeze(g_rt));
    df_seed(seed ^ stream);
    return 1;
}

static ParkWalk case_walk(uint32_t n) {
    ParkWalk w = { .rt = g_rt, .s = &g_shapes[n % FLOW_SHAPES], .dsn = g_dsn };
    snprintf(w.key, sizeof(w.key), "k%04u", n);
    return w;
}

/* A park from inside the retry wait of up to four fulfillments, the row a
 * saved retry rides in */
static void park_in_wait(ParkWalk* w) {
    df_inside(DF_IN_SLEEP, w->dsn, w->key);
    for (int i = 0; i < WAIT_TRIES && df_inside_pending(); i++) df_op_fulfill(w->c, w->s);
    df_inside(DF_IN_NONE, NULL, NULL);
}

static void let_go(ParkWalk* w) {
    GeasStatus released = geas_contract_release(w->c);
    printf("end release %d state %d", released, geas_contract_state(w->c));
    printf(" free %d\n", geas_contract_free(w->c));
}

/* Ends a case one of seven ways. An armed autopark is given one
 * fulfillment and one signal to write a row for before the instance goes,
 * and a park armed for the remedy pass is made by the closing break */
static void end_case(ParkWalk* w) {
    static const char* const k_how[] = { "handoff", "armed release", "armed break", "park break",
                                         "break", "pass park", "wait park" };
    df_follow(w->c, NULL);
    if (!w->c) {
        printf("end none\n");
        return;
    }
    df_op_partial(w->c, w->s);
    uint32_t pick = df_below(END_WAYS);
    GeasStatus parked = GEAS_OK;
    GeasStatus armed = GEAS_OK;
    if (pick == END_HANDOFF || pick == END_PARK_BREAK) parked = geas_instance_park(w->c, w->dsn, w->key);
    if (pick == END_ARMED_RELEASE || pick == END_ARMED_BREAK) armed = geas_contract_set_autopark(w->c, w->dsn, w->key);
    printf("end %s park %d arm %d\n", k_how[pick], parked, armed);
    if (pick == END_ARMED_RELEASE || pick == END_ARMED_BREAK) df_op_fulfill(w->c, w->s), df_op_signal(w->c, w->s);
    if (pick == END_WAIT_PARK) park_in_wait(w);
    if (pick == END_PASS_PARK) df_inside(DF_IN_REMEDY, w->dsn, w->key);
    if (pick == END_HANDOFF || pick == END_ARMED_RELEASE || pick == END_WAIT_PARK) let_go(w);
    else df_park_close(w->c);
    df_inside(DF_IN_NONE, NULL, NULL);
    w->c = NULL;
    df_follow(NULL, NULL);
}

static void park_case(uint32_t n) {
    ParkWalk w = case_walk(n);
    df_follow(NULL, NULL);
    GeasStatus st = geas_contract_sign(g_rt, w.s->name, NULL, 0, 0, &w.c);
    printf("case %u sign %s: %d at %lld\n", n, w.s->name, st, df_now());
    g_clock[n] = df_now();
    if (st != GEAS_OK) return;
    df_follow(w.c, NULL);
    if (df_chance(25)) printf("autopark early: %d\n", geas_contract_set_autopark(w.c, w.dsn, w.key));
    df_park_walk(&w, WALK_OPS);
    end_case(&w);
    g_clock[n] = df_now();
}

/* Takes the key, again after a wrong expected hash left the row there */
static GeasContract* take_case(ParkWalk* w) {
    GeasContract* c = NULL;
    int is_claim = df_chance(55);
    GeasStatus st = GEAS_ERR_VERSION;
    for (int i = 0; i < TAKE_TRIES && st == GEAS_ERR_VERSION; i++) st = df_park_take(w, is_claim, &c);
    if (st != GEAS_OK || !c || !is_claim) return c;
    GeasContract* again = NULL;
    st = geas_instance_claim(w->rt, w->dsn, w->key, 0, &again);
    printf("claim again: %d fresh %d\n", st, again != NULL);
    return c;
}

static void resume_case(uint32_t n) {
    static const long long k_ahead[] = { 0, 0, 10, 40, 150, 600, 3000, -30 };
    ParkWalk w = case_walk(n);
    df_follow(NULL, NULL);
    df_clock_set(g_clock[n] + k_ahead[df_below(8)]);
    printf("case %u key %s parked at %lld now %lld\n", n, w.key, g_clock[n], df_now());
    w.c = take_case(&w);
    if (!w.c) return;
    df_follow(w.c, NULL);
    df_op_partial(w.c, w.s);
    df_park_walk(&w, WALK_OPS);
    end_case(&w);
}

static int run_walks(const char* mode, const char* dsn, uint32_t cases, uint64_t seed) {
    int is_park = strcmp(mode, "park") == 0;
    if (cases > MAX_CASES) cases = MAX_CASES;
    g_dsn = dsn;
    for (uint32_t i = 0; i < cases; i++) g_clock[i] = 1000;
    if (!is_park && cross_clock_read(dsn, g_clock, cases)) return 2;
    if (!start(seed, is_park ? k_park_stream : k_resume_stream)) return 2;
    for (uint32_t i = 0; i < cases; i++) {
        if (is_park) park_case(i);
        else resume_case(i);
    }
    geas_runtime_shutdown(g_rt);
    printf("done\n");
    if (is_park && cross_clock_write(dsn, g_clock, cases)) return 2;
    return cross_dump_rows(dsn) < 0 ? 2 : 0;
}

static int usage(void) {
    fprintf(stderr, "usage: cross_flow park|resume STORE CASES SEED\n"
                    "       cross_flow older SRC DST VERSION\n"
                    "       cross_flow rows STORE\n"
                    "       cross_flow course-park STORE\n"
                    "       cross_flow course-take STORE\n"
                    "       cross_flow fork-park|fork-take|fork-rows STORE\n"
                    "       cross_flow wait-park|wait-take|wait-rows STORE\n"
                    "       cross_flow courses-park|courses-resume STORE CASES SEED\n"
                    "       cross_flow amend-park|amend-resume STORE CASES SEED\n");
    return 2;
}

static int is_walks_mode(const char* mode) {
    return strncmp(mode, "courses-", 8) == 0 || strncmp(mode, "amend-", 6) == 0;
}

int main(int argc, char** argv) {
    if (argc < 3) return usage();
    const char* mode = argv[1];
    if (strcmp(mode, "rows") == 0) return cross_dump_rows(argv[2]) < 0 ? 2 : 0;
    if (strcmp(mode, "course-park") == 0) return cross_course_park(argv[2]);
    if (strcmp(mode, "course-take") == 0) return cross_course_take(argv[2]);
    if (strcmp(mode, "fork-park") == 0) return cross_fork_park(argv[2]);
    if (strcmp(mode, "fork-take") == 0) return cross_fork_take(argv[2]);
    if (strcmp(mode, "fork-rows") == 0) return cross_fork_rows(argv[2]);
    if (strcmp(mode, "wait-park") == 0) return cross_wait_park(argv[2]);
    if (strcmp(mode, "wait-take") == 0) return cross_wait_take(argv[2]);
    if (strcmp(mode, "wait-rows") == 0) return cross_wait_rows(argv[2]);
    if (argc < 5) return usage();
    if (strcmp(mode, "older") == 0) return cross_downgrade(argv[2], argv[3], atoi(argv[4]));
    uint32_t cases = (uint32_t)strtoul(argv[3], NULL, 10);
    uint64_t seed = strtoull(argv[4], NULL, 10);
    if (is_walks_mode(mode)) return cross_walks(mode, argv[2], cases, seed);
    if (strcmp(mode, "park") != 0 && strcmp(mode, "resume") != 0) return usage();
    return run_walks(mode, argv[2], cases, seed);
}
