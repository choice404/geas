/* diff_coursepark: the park ops a course walk draws beside the plain ones,
 * shared by diff_course and cross_flow. A park by C string and by String
 * value with the refusals each spelling has, an autopark armed and cleared,
 * a park armed for the inside of a retry wait, a body, a remedy, or a step,
 * a release, a resume and a claim into a fresh handle while the first one
 * is still live, and the hand off in its order, park, release, claim. A
 * take settles the fresh course before anything is read. Every status is
 * printed, and after every op that can write the row, the row itself, read
 * by SQLite alone, every column but gen */
#include "cross.h"
#include "diff_course.h"

#include <stdio.h>
#include <string.h>

enum { WAIT_TRIES = 4 };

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

void dc_row(const CourseWalk* w) {
    printf(" ");
    cross_dump_key(w->dsn, w->key);
}

/* No expected hash, the registered one, or one no contract carries */
static uint64_t pick_hash(const CourseShape* s, const char** label) {
    uint32_t pick = dc_below(100);
    *label = pick < 50 ? "none" : pick < 92 ? "right" : "wrong";
    if (pick < 50) return 0;
    return pick < 92 ? s->desc.shape_hash : s->desc.shape_hash + 1;
}

GeasStatus dc_take(CourseWalk* w, CourseHost* host, const CourseShape* as, int is_claim,
                   GeasContract** out) {
    const char* label = NULL;
    uint64_t hash = pick_hash(as, &label);
    int is_value = !is_claim && dc_chance(30);
    const char* how = is_claim ? "claim" : is_value ? "resume_v" : "resume";
    GeasValue dsn = str_val(w->dsn);
    GeasValue key = str_val(w->key);
    GeasStatus st;
    dc_inside(DC_AT_NONE, 0, NULL, NULL);
    dc_seen(NULL);
    if (dc_chance(20)) dc_op_inside(w, 1);
    printf("take %s key %s as %s v%u hash %s at %lld\n", how, w->key, as->name, as->desc.version,
           label, dc_now());
    *out = NULL;
    if (is_claim) st = geas_instance_claim(host->rt, w->dsn, w->key, hash, out);
    else if (is_value) st = geas_instance_resume_v(host->rt, &dsn, &key, hash, out);
    else st = geas_instance_resume(host->rt, w->dsn, w->key, hash, out);
    dc_settle(host, *out);
    printf(" take %s: %d fresh %d amended %u at %lld\n", how, st, *out != NULL,
           geas_contract_amended_from(*out), dc_now());
    return st;
}

static void op_park(CourseWalk* w) {
    uint32_t pick = dc_below(100);
    GeasValue dsn = str_val(w->dsn);
    GeasValue key = str_val(w->key);
    GeasValue wrong = int_val(7);
    const char* how = "plain";
    GeasStatus st;
    if (pick < 65) st = geas_instance_park(w->c, w->dsn, w->key);
    else if (pick < 88) how = "value", st = geas_instance_park_v(w->c, &dsn, &key);
    else if (pick < 92) how = "int key", st = geas_instance_park_v(w->c, &dsn, &wrong);
    else if (pick < 96) how = "int dsn", st = geas_instance_park_v(w->c, &wrong, &key);
    else how = "no dsn", st = geas_instance_park(w->c, NULL, w->key);
    printf("park %s: %d state %d at %lld\n", how, st, geas_contract_state(w->c), dc_now());
    dc_row(w);
}

static void op_autopark(CourseWalk* w) {
    uint32_t pick = dc_below(100);
    const char* how = pick < 70 ? "arm" : pick < 90 ? "clear" : "no key";
    GeasStatus st;
    if (pick < 70) st = geas_contract_set_autopark(w->c, w->dsn, w->key);
    else if (pick < 90) st = geas_contract_set_autopark(w->c, NULL, NULL);
    else st = geas_contract_set_autopark(w->c, w->dsn, NULL);
    if (st == GEAS_OK && pick < 90) w->is_armed = pick < 70;
    dc_settle(w->host, w->c);
    printf("autopark %s: %d\n", how, st);
    dc_row(w);
}

static void op_release(CourseWalk* w) {
    printf("release at %lld\n", dc_now());
    GeasStatus st = geas_contract_release(w->c);
    dc_settle(w->host, w->c);
    printf(" release %d state %d\n", st, geas_contract_state(w->c));
    dc_row(w);
}

/* Break, then free, the old handle's events told apart from the fresh one's */
static void close_beside(CourseWalk* w, GeasContract* old) {
    printf("beside break at %lld\n", dc_now());
    GeasStatus st = geas_contract_break(old);
    dc_settle(w->host, old);
    printf(" beside break %d state %d", st, geas_contract_state(old));
    dc_forget(old);
    printf(" free %d\n", geas_contract_free(old));
}

/* A fresh handle from the row while the first one is still held, which is
 * then broken and freed, an armed autopark writing its last row */
static void op_swap(CourseWalk* w) {
    GeasContract* fresh = NULL;
    GeasContract* old = w->c;
    dc_beside(old);
    GeasStatus st = dc_take(w, w->host, w->s, dc_chance(40), &fresh);
    if (st != GEAS_OK || !fresh) {
        dc_beside(NULL);
        return;
    }
    w->c = fresh;
    dc_op_info(w);
    dc_op_partial(w);
    close_beside(w, old);
    dc_settle(w->host, fresh);
    w->is_armed = 0;
    dc_row(w);
}

/* Park, release, claim: the walk goes on with the claimed handle, or ends
 * when the claim found nothing to take */
static void op_handoff(CourseWalk* w) {
    GeasStatus parked = geas_instance_park(w->c, w->dsn, w->key);
    printf("handoff park %d at %lld\n", parked, dc_now());
    dc_row(w);
    GeasStatus released = geas_contract_release(w->c);
    dc_settle(w->host, w->c);
    printf(" handoff release %d state %d", released, geas_contract_state(w->c));
    dc_forget(w->c);
    printf(" free %d\n", geas_contract_free(w->c));
    w->c = NULL;
    w->is_armed = 0;
    GeasContract* fresh = NULL;
    if (dc_take(w, w->host, w->s, 1, &fresh) != GEAS_OK || !fresh) return;
    w->c = fresh;
    dc_op_info(w);
    dc_op_partial(w);
    dc_row(w);
}

static void plain_op(CourseWalk* w, uint32_t op) {
    if (op < 28) dc_op_signal(w);
    else if (op < 50) dc_op_clock(w);
    else if (op < 58) dc_op_info(w);
    else if (op < 66) dc_op_partial(w);
    else if (op < 74) dc_rescript(), dc_print_scripts(w->s);
    else if (op < 80) dc_op_cancel(w);
    else if (op < 86) dc_op_break(w);
    else dc_op_fulfill(w);
}

void dc_park_walk(CourseWalk* w, uint32_t max_ops) {
    uint32_t nops = 1 + dc_below(max_ops);
    for (uint32_t i = 0; i < nops && w->c; i++) {
        uint32_t op = dc_below(100);
        if (op < 50) plain_op(w, op * 2);
        else if (op < 64) op_park(w);
        else if (op < 70) op_autopark(w);
        else if (op < 82) dc_op_inside(w, 1);
        else if (op < 86) op_release(w);
        else if (op < 95) op_swap(w);
        else op_handoff(w);
        if (w->c && w->is_armed) dc_row(w);
    }
}

/* ---- the ends ---- */

/* A park armed for the next retry wait, and the signals and ticks that may
 * bring the course to one */
static void park_in_wait(CourseWalk* w) {
    dc_script_fail_once();
    dc_inside(DC_AT_SLEEP, DC_DO_PARK, w->dsn, w->key);
    for (int i = 0; i < WAIT_TRIES && dc_inside_pending(); i++) {
        dc_op_signal(w);
        if (dc_inside_pending()) dc_op_clock(w);
    }
    /* No wait came, so the row is parked from the host instead */
    if (dc_inside_pending()) printf("end wait park by host %d\n", geas_instance_park(w->c, w->dsn, w->key));
    dc_inside(DC_AT_NONE, 0, NULL, NULL);
}

static void let_go(CourseWalk* w) {
    printf("end release at %lld\n", dc_now());
    GeasStatus released = geas_contract_release(w->c);
    dc_settle(w->host, w->c);
    printf(" end release %d state %d", released, geas_contract_state(w->c));
    dc_forget(w->c);
    printf(" free %d\n", geas_contract_free(w->c));
}

void dc_end(CourseWalk* w, uint32_t how) {
    static const char* const k_how[DC_END_WAYS] = { "handoff", "armed release", "armed clear",
                                                    "wait park", "park break", "break", "pass park" };
    if (!w->c) {
        printf("end none\n");
        dc_row(w);
        return;
    }
    dc_op_partial(w);
    dc_op_info(w);
    int is_armed_end = how == DC_END_ARMED_RELEASE || how == DC_END_ARMED_CLEAR;
    GeasStatus parked = GEAS_OK;
    GeasStatus armed = GEAS_OK;
    if (how == DC_END_HANDOFF || how == DC_END_PARK_BREAK || how == DC_END_PASS_PARK) parked = geas_instance_park(w->c, w->dsn, w->key);
    if (is_armed_end) armed = geas_contract_set_autopark(w->c, w->dsn, w->key);
    printf("end %s park %d arm %d\n", k_how[how], parked, armed);
    if (is_armed_end) dc_op_signal(w), dc_op_clock(w);
    if (how == DC_END_WAIT_PARK) park_in_wait(w);
    if (how == DC_END_PASS_PARK) dc_inside(DC_AT_REMEDY, DC_DO_PARK, w->dsn, w->key);
    /* The autopark cleared, the row stays as its last write left it, the
     * row a process that died there would leave */
    if (how == DC_END_ARMED_CLEAR) printf("end clear %d\n", geas_contract_set_autopark(w->c, NULL, NULL));
    if (how == DC_END_HANDOFF || how == DC_END_ARMED_RELEASE || how == DC_END_WAIT_PARK) {
        let_go(w);
    } else {
        dc_op_break(w);
        dc_forget(w->c);
        printf("end free %d\n", geas_contract_free(w->c));
    }
    dc_inside(DC_AT_NONE, 0, NULL, NULL);
    w->c = NULL;
    w->is_armed = 0;
    dc_row(w);
}
