/* diff_flow: random workflow contracts through the public surface alone, on
 * a fixed clock the walk moves by hand. Random descriptors (diff_flowshape.c)
 * carry within, after, retry with every option, signals, remedies with
 * their own terms, and a contract term. Each instance then takes a random
 * walk over the ops of diff_flowwalk.c: fulfillments that fail a set number
 * of times by status or by Err variant before they answer, bodies that move
 * the clock, signals early and late and malformed, payload reads, clock
 * steps, instance and runtime ticks, cancel requests, breaks, frees, and
 * every partial and remedy read. Retry and remedy waits go through the host
 * sleep function, which moves the clock too. One host thread and one
 * worker, so the walk is fixed and its output must be the recorded bytes,
 * tests/engine/golden.
 *
 * With a store path the run goes on to the park segment, a quarter as many
 * cases over the same descriptors whose walk draws the park ops of
 * diff_flowpark.c beside the plain ones: park and its value spelling, an
 * autopark armed and cleared, a park from inside a wait and a remedy, a
 * release, a resume and a claim into a fresh handle, and the hand off. The
 * path is a file of this run alone, so no two runs share a row.
 *
 *   diff_flow [cases] [seed] [store] */
#include "diff_flow.h"

#include <stdio.h>
#include <stdlib.h>

enum { MAX_OPS = 30, PARK_OPS = 24 };

static GeasRuntime* g_rt;
static FlowShape g_shapes[FLOW_SHAPES];
static uint32_t g_nshapes;

/* One instance's walk; answers 1 when the handle was freed */
static int walk(GeasContract* c, const FlowShape* s) {
    uint32_t nops = 1 + df_below(MAX_OPS);
    for (uint32_t i = 0; i < nops; i++) {
        uint32_t op = df_below(100);
        if (op < 34) df_op_fulfill(c, s);
        else if (op < 46) df_op_signal(c, s);
        else if (op < 50) df_op_payload(c, s);
        else if (op < 64) df_op_clock(c);
        else if (op < 76) df_op_partial(c, s);
        else if (op < 82) df_op_cancel(c);
        else if (op < 92) df_op_break(c);
        else {
            GeasStatus st = geas_contract_free(c);
            printf("free %d\n", st);
            if (st == GEAS_OK) return 1;
        }
    }
    return 0;
}

static void run_case(uint32_t n) {
    const FlowShape* s = &g_shapes[df_below(g_nshapes)];
    GeasContract* c = NULL;
    df_follow(NULL, NULL);
    GeasStatus st = geas_contract_sign(g_rt, s->name, NULL, 0, 0, &c);
    printf("case %u sign %s: %d at %lld\n", n, s->name, st, df_now());
    if (st != GEAS_OK) return;
    df_follow(c, NULL);
    if (walk(c, s)) return;
    df_op_partial(c, s);
    df_op_break(c);
    df_op_partial(c, s);
    printf("end free %d\n", geas_contract_free(c));
}

/* One instance through the park ops, under a key of its own */
static void run_park_case(uint32_t n, const char* dsn) {
    ParkWalk w = { .rt = g_rt, .s = &g_shapes[df_below(g_nshapes)], .dsn = dsn };
    snprintf(w.key, sizeof(w.key), "p%u", n);
    df_follow(NULL, NULL);
    GeasStatus st = geas_contract_sign(g_rt, w.s->name, NULL, 0, 0, &w.c);
    printf("park case %u sign %s: %d at %lld\n", n, w.s->name, st, df_now());
    if (st != GEAS_OK) return;
    df_follow(w.c, NULL);
    df_park_walk(&w, PARK_OPS);
    if (!w.c) return;
    df_op_partial(w.c, w.s);
    df_park_close(w.c);
}

static void null_probes(void) {
    const GeasValue* payload = NULL;
    printf("null %d %d %d %d %d %d %d\n", geas_signal(NULL, "s", NULL, 0),
           geas_signal_payload(NULL, "s", &payload), geas_instance_tick(NULL),
           geas_runtime_tick(NULL), geas_runtime_start_ticker(NULL, 10),
           geas_runtime_stop_ticker(NULL), geas_runtime_start_ticker(g_rt, 0));
    printf("null reads %d %d %d %zu\n", geas_partial_lapsed(NULL, "p0"),
           geas_contract_term_lapsed(NULL), geas_remedy_state(NULL, "r0"),
           geas_partial_remedy_count(NULL));
}

static void null_park_probes(const char* dsn) {
    GeasContract* out = NULL;
    printf("null park %d %d %d %d %d %d\n", geas_instance_park(NULL, dsn, "k"),
           geas_instance_resume(NULL, dsn, "k", 0, &out), geas_instance_claim(NULL, dsn, "k", 0, &out),
           geas_contract_release(NULL), geas_contract_set_autopark(NULL, dsn, "k"),
           geas_instance_resume(g_rt, dsn, "nobody", 0, &out));
    printf("null park args %d %d %d %d\n", geas_instance_resume(g_rt, NULL, "k", 0, &out),
           geas_instance_resume(g_rt, dsn, NULL, 0, &out), geas_instance_claim(g_rt, dsn, "k", 0, NULL),
           geas_instance_claim(g_rt, dsn, "nobody", 0, &out));
}

int main(int argc, char** argv) {
    uint32_t cases = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 10) : 500;
    uint64_t seed = argc > 2 ? strtoull(argv[2], NULL, 10) : 0;
    const char* dsn = argc > 3 ? argv[3] : NULL;
    df_seed(seed);
    g_rt = df_start();
    if (!g_rt) return 2;
    g_nshapes = FLOW_SHAPES;
    for (uint32_t k = 0; k < g_nshapes; k++) df_gen_shape(g_rt, &g_shapes[k], k);
    printf("freeze %d\n", geas_runtime_freeze(g_rt));
    null_probes();
    for (uint32_t i = 0; i < cases; i++) run_case(i);
    if (dsn) null_park_probes(dsn);
    for (uint32_t i = 0; dsn && i < cases / 4; i++) run_park_case(i, dsn);
    geas_runtime_shutdown(g_rt);
    printf("done\n");
    return 0;
}
