/* diff_flowpark: the park ops a workflow walk draws beside the plain ones,
 * shared by diff_flow's park segment and cross_flow. A park by C string and
 * by String value with the refusals each spelling has, an autopark armed
 * and cleared, a park from inside a retry wait, a remedy wait, a remedy
 * body, and a pledge body, a release from the host and from a body, a
 * resume and a claim into a fresh handle while the first one is still
 * live, and the hand off in its order, park, release, claim. Every status
 * is printed; the row itself is read by whoever owns the store */
#include "diff_flow.h"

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

/* No expected hash, the registered one, or one no contract carries */
static uint64_t pick_hash(const FlowShape* s, const char** label) {
    uint32_t pick = df_below(100);
    *label = pick < 50 ? "none" : pick < 92 ? "right" : "wrong";
    if (pick < 50) return 0;
    return pick < 92 ? s->desc.shape_hash : s->desc.shape_hash + 1;
}

GeasStatus df_park_take(ParkWalk* w, int is_claim, GeasContract** out) {
    const char* label = NULL;
    uint64_t hash = pick_hash(w->s, &label);
    int is_value = !is_claim && df_chance(30);
    GeasValue dsn = str_val(w->dsn);
    GeasValue key = str_val(w->key);
    GeasStatus st;
    if (is_claim) st = geas_instance_claim(w->rt, w->dsn, w->key, hash, out);
    else if (is_value) st = geas_instance_resume_v(w->rt, &dsn, &key, hash, out);
    else st = geas_instance_resume(w->rt, w->dsn, w->key, hash, out);
    printf("take %s key %s hash %s: %d fresh %d at %lld\n",
           is_claim ? "claim" : is_value ? "resume_v" : "resume", w->key, label, st,
           *out != NULL, df_now());
    return st;
}

void df_park_close(GeasContract* c) {
    df_op_break(c);
    printf("end free %d\n", geas_contract_free(c));
}

static void op_park(ParkWalk* w) {
    uint32_t pick = df_below(100);
    GeasValue dsn = str_val(w->dsn);
    GeasValue key = str_val(w->key);
    GeasValue wrong = int_val(7);
    const char* how = "plain";
    GeasStatus st;
    if (pick < 60) st = geas_instance_park(w->c, w->dsn, w->key);
    else if (pick < 85) how = "value", st = geas_instance_park_v(w->c, &dsn, &key);
    else if (pick < 90) how = "int key", st = geas_instance_park_v(w->c, &dsn, &wrong);
    else if (pick < 95) how = "int dsn", st = geas_instance_park_v(w->c, &wrong, &key);
    else how = "no dsn", st = geas_instance_park(w->c, NULL, w->key);
    printf("park %s: %d state %d at %lld\n", how, st, geas_contract_state(w->c), df_now());
}

static void op_autopark(ParkWalk* w) {
    uint32_t pick = df_below(100);
    const char* how = pick < 70 ? "arm" : pick < 90 ? "clear" : "no key";
    GeasStatus st;
    if (pick < 70) st = geas_contract_set_autopark(w->c, w->dsn, w->key);
    else if (pick < 90) st = geas_contract_set_autopark(w->c, NULL, NULL);
    else st = geas_contract_set_autopark(w->c, w->dsn, NULL);
    printf("autopark %s: %d\n", how, st);
}

/* Arms one call from inside, then the fulfillment or the break that
 * reaches the place it was armed for when the walk's draws allow it */
static void op_inside(ParkWalk* w) {
    static const int k_where[] = { DF_IN_SLEEP, DF_IN_SLEEP, DF_IN_REMEDY, DF_IN_REMEDY,
                                   DF_IN_BODY, DF_IN_BODY_RELEASE };
    int where = k_where[df_below(6)];
    int is_break = where == DF_IN_REMEDY ? df_chance(60) : where == DF_IN_SLEEP && df_chance(30);
    printf("inside %d by %s\n", where, is_break ? "break" : "fulfill");
    df_inside(where, w->dsn, w->key);
    if (is_break) df_op_break(w->c);
    else df_op_fulfill(w->c, w->s);
    df_inside(DF_IN_NONE, NULL, NULL);
}

static void op_release(ParkWalk* w) {
    GeasStatus st = geas_contract_release(w->c);
    printf("release %d state %d\n", st, geas_contract_state(w->c));
}

/* A fresh handle from the row while the first one is still held, which is
 * then broken and freed, an armed autopark writing its last row */
static void op_swap(ParkWalk* w) {
    GeasContract* fresh = NULL;
    if (df_park_take(w, df_chance(40), &fresh) != GEAS_OK || !fresh) return;
    df_follow(fresh, w->c);
    df_op_partial(fresh, w->s);
    df_park_close(w->c);
    w->c = fresh;
    df_follow(fresh, NULL);
}

/* Park, release, claim: the walk goes on with the claimed handle, or ends
 * when the claim found nothing to take */
static void op_handoff(ParkWalk* w) {
    GeasStatus parked = geas_instance_park(w->c, w->dsn, w->key);
    GeasStatus released = geas_contract_release(w->c);
    printf("handoff park %d release %d state %d", parked, released, geas_contract_state(w->c));
    printf(" free %d\n", geas_contract_free(w->c));
    w->c = NULL;
    df_follow(NULL, NULL);
    GeasContract* fresh = NULL;
    if (df_park_take(w, 1, &fresh) != GEAS_OK || !fresh) return;
    w->c = fresh;
    df_follow(fresh, NULL);
    df_op_partial(fresh, w->s);
}

void df_park_walk(ParkWalk* w, uint32_t max_ops) {
    uint32_t nops = 1 + df_below(max_ops);
    for (uint32_t i = 0; i < nops && w->c; i++) {
        uint32_t op = df_below(100);
        if (op < 20) df_op_fulfill(w->c, w->s);
        else if (op < 28) df_op_signal(w->c, w->s);
        else if (op < 31) df_op_payload(w->c, w->s);
        else if (op < 41) df_op_clock(w->c);
        else if (op < 48) df_op_partial(w->c, w->s);
        else if (op < 50) df_op_cancel(w->c);
        else if (op < 53) df_op_break(w->c);
        else if (op < 55) df_op_settle(w->c, w->s);
        else if (op < 69) op_park(w);
        else if (op < 75) op_autopark(w);
        else if (op < 82) op_inside(w);
        else if (op < 87) op_release(w);
        else if (op < 95) op_swap(w);
        else op_handoff(w);
    }
}
