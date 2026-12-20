/* What diff_flow's walk shares with its descriptors, diff_flowshape.c, with
 * the ops every walk draws from, diff_flowwalk.c, and with the park ops,
 * diff_flowpark.c */
#pragma once

#include <geas/geas.h>

#include <stdint.h>

enum { FLOW_SHAPES = 10, FLOW_ITEMS = 7, FLOW_SUBS = 2, FLOW_REMEDIES = 3, FLOW_TERMS = 12 };

typedef struct FlowShape {
    char name[16];
    char item_names[FLOW_ITEMS][12];
    char remedy_names[FLOW_REMEDIES][12];
    GeasPledgeDesc pledges[FLOW_ITEMS];
    uint8_t kinds[FLOW_ITEMS];
    GeasTermDesc pledge_terms[FLOW_ITEMS];
    GeasTermDesc sub_terms[FLOW_SUBS];
    GeasItemRef after[FLOW_TERMS][2];
    uint32_t retry_on[FLOW_TERMS][2];
    GeasRemedyDesc remedies[FLOW_REMEDIES];
    const char* subs[FLOW_SUBS];
    GeasContractDesc desc;
    int is_registered;
} FlowShape;

/* The seeded generator; df_seed starts a stream of its own */
void df_seed(uint64_t seed);
uint32_t df_below(uint32_t n);
int df_chance(uint32_t percent);

/* The thunks every descriptor names */
GeasStatus df_body(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out);
GeasStatus df_remedy(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out);

/* Fills and registers shape k, printing what it registered */
void df_gen_shape(GeasRuntime* rt, FlowShape* s, uint32_t k);

/* ---- the walk, diff_flowwalk.c ---- */

/* One runtime with one worker on the walk's clock and event hook */
GeasRuntime* df_start(void);
long long df_now(void);
void df_clock_set(long long ms);

/* The handles the event hook tells apart: own prints 1, beside prints 2 */
void df_follow(GeasContract* own, GeasContract* beside);

void df_op_fulfill(GeasContract* c, const FlowShape* s);
void df_op_settle(GeasContract* c, const FlowShape* s);
void df_op_signal(GeasContract* c, const FlowShape* s);
void df_op_payload(GeasContract* c, const FlowShape* s);
void df_op_clock(GeasContract* c);
void df_op_partial(GeasContract* c, const FlowShape* s);
void df_op_cancel(GeasContract* c);
void df_op_break(GeasContract* c);

/* A call made once from inside the next retry or remedy wait, remedy body,
 * or pledge body on the followed instance: a park under key, or a release */
enum { DF_IN_NONE = 0, DF_IN_SLEEP, DF_IN_REMEDY, DF_IN_BODY, DF_IN_BODY_RELEASE };
void df_inside(int where, const char* dsn, const char* key);
int df_inside_pending(void);

/* ---- the park ops, diff_flowpark.c ---- */

typedef struct ParkWalk {
    GeasRuntime* rt;
    /* The handle the walk drives, NULL once nothing is left to drive */
    GeasContract* c;
    const FlowShape* s;
    const char* dsn;
    char key[24];
} ParkWalk;

/* Reads the row under the walk's key into a fresh handle, by resume, its
 * value spelling, or claim, with a right, absent, or wrong expected hash */
GeasStatus df_park_take(ParkWalk* w, int is_claim, GeasContract** out);

/* Up to max_ops draws over the plain ops and the park ops */
void df_park_walk(ParkWalk* w, uint32_t max_ops);

/* Break, then free, each printed; the hook forgets the handle */
void df_park_close(GeasContract* c);
