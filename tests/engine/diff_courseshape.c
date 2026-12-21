/* diff_courseshape: the random contracts the course walks sign. Pledges and
 * signals, subcontracts, some of them transactional, within, after, and
 * retry with every option, remedies with their own terms, a contract term,
 * vows with defaults, and a course of up to nine steps: calls with and
 * without a question mark, togethers of two or three calls, selects over
 * signal and timeout arms, sleeps, awaits with and without a within, loops
 * back to an earlier step, a read of the clock, a stop on a status or on an
 * answer no course gives, a call the runtime refuses outright, and in
 * about half the courses one fork of two or three lanes, each of up to two
 * steps that call, read the clock, await, sleep, select, stop, or make a
 * call off a lane's rules */
#include "diff_course.h"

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

/* ---- items, terms, remedies, vows ---- */

/* The subcontract an item joins, or -1. A signal inside a transactional
 * one is refused at sign, so it lands there only now and then */
int32_t dc_draw_sub(const CourseShape* s, int is_signal) {
    if (s->desc.nsubs == 0 || !dc_chance(45)) return -1;
    int32_t sub = (int32_t)dc_below(s->desc.nsubs);
    if (is_signal && s->sub_flags[sub] && !dc_chance(4)) return -1;
    return sub;
}

static int in_transactional(const CourseShape* s, uint32_t i) {
    int32_t sub = s->pledges[i].sub;
    return sub >= 0 && (uint32_t)sub < s->desc.nsubs && s->sub_flags[sub];
}

static void gen_items(CourseShape* s) {
    GeasContractDesc* d = &s->desc;
    d->npledges = 3 + dc_below(DC_ITEMS - 2);
    for (uint32_t i = 0; i < d->npledges; i++) {
        int is_signal = i > 1 && dc_chance(35);
        snprintf(s->item_names[i], sizeof(s->item_names[i]), "%c%u", is_signal ? 's' : 'p', i);
        s->kinds[i] = (uint8_t)(is_signal ? GEAS_KIND_SIGNAL : GEAS_KIND_PLEDGE);
        int32_t sub = dc_draw_sub(s, is_signal);
        uint32_t nargs = is_signal ? dc_below(3) : dc_below(2);
        s->pledges[i] = (GeasPledgeDesc){ s->item_names[i], NULL, nargs,
                                          is_signal ? NULL : dc_body(i), sub };
    }
    /* Every subcontract holds at least one item */
    for (uint32_t k = 0; k < d->nsubs; k++) {
        int is_held = 0;
        for (uint32_t i = 0; i < d->npledges; i++) is_held |= s->pledges[i].sub == (int32_t)k;
        if (!is_held) s->pledges[dc_below(2)].sub = (int32_t)k;
    }
    d->pledges = s->pledges;
    d->pledge_kinds = s->kinds;
}

/* One or two items an after names: an earlier item or a subcontract */
static void gen_after(CourseShape* s, GeasTermDesc* t, uint32_t self, int is_sub) {
    if (s->nterms >= DC_TERMS || !dc_chance(15)) return;
    GeasItemRef* refs = s->after[s->nterms];
    uint32_t n = 1 + dc_below(2);
    for (uint32_t i = 0; i < n; i++) {
        int to_sub = s->desc.nsubs > 0 && dc_chance(25);
        uint32_t limit = to_sub ? s->desc.nsubs : (is_sub ? s->desc.npledges : self);
        if (limit == 0) return;
        refs[i].kind = to_sub ? GEAS_REF_SUB : GEAS_REF_PLEDGE;
        refs[i].index = dc_below(limit);
    }
    t->after = refs;
    t->nafter = n;
    s->nterms++;
}

static void gen_retry(CourseShape* s, GeasTermDesc* t) {
    if (s->nterms >= DC_TERMS || !dc_chance(55)) return;
    static const double k_backoff[] = { 0.0, 1.0, 1.5, 2.0 };
    t->retry_count = 1 + dc_below(3);
    t->retry_every_ms = dc_below(4) * 15;
    t->retry_backoff = k_backoff[dc_below(4)];
    t->retry_cap_ms = dc_chance(30) ? 40 : 0;
    uint32_t non = dc_below(3);
    for (uint32_t i = 0; i < non; i++) s->retry_on[s->nterms][i] = i;
    t->nretry_on = non;
    t->retry_on = non ? s->retry_on[s->nterms] : NULL;
    s->nterms++;
}

static void gen_within(GeasTermDesc* t, uint32_t percent) {
    if (dc_chance(percent)) t->within_ms = 40 + dc_below(40) * 10;
}

void dc_gen_terms(CourseShape* s) {
    int has_terms = 0;
    s->nterms = 0;
    memset(s->pledge_terms, 0, sizeof(s->pledge_terms));
    memset(s->sub_terms, 0, sizeof(s->sub_terms));
    for (uint32_t i = 0; i < s->desc.npledges; i++) {
        GeasTermDesc* t = &s->pledge_terms[i];
        if (!dc_chance(60)) continue;
        gen_within(t, 30);
        gen_after(s, t, i, 0);
        /* A retry inside a transactional subcontract is refused at sign */
        if (s->kinds[i] == GEAS_KIND_PLEDGE && (!in_transactional(s, i) || dc_chance(4))) gen_retry(s, t);
        has_terms = 1;
    }
    s->desc.pledge_terms = has_terms ? s->pledge_terms : NULL;
    has_terms = 0;
    for (uint32_t k = 0; k < s->desc.nsubs; k++) {
        if (!dc_chance(30)) continue;
        gen_within(&s->sub_terms[k], 60);
        gen_after(s, &s->sub_terms[k], 0, 1);
        has_terms = 1;
    }
    s->desc.sub_terms = has_terms ? s->sub_terms : NULL;
}

/* Remedies on pledges, taking the Ok value or nothing */
void dc_gen_remedies(CourseShape* s) {
    uint32_t n = dc_chance(75) ? 1 + dc_below(DC_REMEDIES) : 0;
    uint32_t made = 0;
    for (uint32_t r = 0; r < n; r++) {
        uint32_t target = dc_below(s->desc.npledges);
        if (s->kinds[target] != GEAS_KIND_PLEDGE) continue;
        snprintf(s->remedy_names[made], sizeof(s->remedy_names[made]), "r%u", made);
        GeasRemedyDesc* rd = &s->remedies[made];
        *rd = (GeasRemedyDesc){ s->remedy_names[made], NULL, target, dc_below(2), dc_remedy(made), { 0 } };
        gen_within(&rd->terms, 30);
        gen_retry(s, &rd->terms);
        made++;
    }
    s->desc.nremedies = made;
    s->desc.remedies = made ? s->remedies : NULL;
}

static void gen_vows(CourseShape* s) {
    uint32_t n = dc_below(DC_VOWS + 1);
    for (uint32_t j = 0; j < n; j++) {
        int is_string = dc_chance(40);
        snprintf(s->vow_names[j], sizeof(s->vow_names[j]), "v%u", j);
        s->vows[j] = (GeasVowDesc){ s->vow_names[j], is_string ? GEAS_TY_STRING : GEAS_TY_INT, 1,
                                    is_string ? str_val("first") : int_val(100 + (int64_t)j) };
    }
    s->desc.nvows = n;
    s->desc.vows = n ? s->vows : NULL;
}

/* ---- the course ---- */

/* The plain pledges in a drawn order, and the signals */
typedef struct Pool {
    uint32_t pledges[DC_ITEMS];
    uint32_t npledges;
    uint32_t used;
    uint32_t signals[DC_ITEMS];
    uint32_t nsignals;
} Pool;

static Pool pool_of(const CourseShape* s) {
    Pool p;
    memset(&p, 0, sizeof(p));
    for (uint32_t i = 0; i < s->desc.npledges; i++) {
        if (s->kinds[i] == GEAS_KIND_SIGNAL) p.signals[p.nsignals++] = i;
        else p.pledges[p.npledges++] = i;
    }
    for (uint32_t i = p.npledges; i > 1; i--) {
        uint32_t j = dc_below(i);
        uint32_t held = p.pledges[i - 1];
        p.pledges[i - 1] = p.pledges[j];
        p.pledges[j] = held;
    }
    return p;
}

/* A pledge no step called yet, any pledge once every one was */
static uint32_t next_pledge(Pool* p) {
    if (p->used < p->npledges && !dc_chance(8)) return p->pledges[p->used++];
    return p->pledges[dc_below(p->npledges)];
}

static void gen_together(CourseStep* st, Pool* p) {
    uint32_t left = p->npledges - p->used;
    st->kind = DC_TOGETHER;
    st->nparts = (uint8_t)(left >= 3 && dc_chance(50) ? 3 : 2);
    for (uint32_t i = 0; i < st->nparts; i++) st->parts[i] = next_pledge(p);
}

static void gen_select(CourseStep* st, const Pool* p) {
    st->kind = DC_SELECT;
    st->nparts = (uint8_t)(1 + dc_below(DC_PARTS));
    for (uint32_t i = 0; i < st->nparts; i++) {
        st->is_timeout[i] = p->nsignals == 0 || dc_chance(45);
        st->parts[i] = p->nsignals ? p->signals[dc_below(p->nsignals)] : 0;
        st->part_ms[i] = 20 + (int64_t)dc_below(30) * 10;
    }
}

static void gen_wait(CourseStep* st, const Pool* p, int is_await) {
    st->kind = is_await && p->nsignals ? DC_AWAIT : DC_SLEEP;
    st->ms = dc_chance(6) ? -5 * (int64_t)dc_below(2) : 10 + (int64_t)dc_below(30) * 10;
    if (st->kind == DC_SLEEP) return;
    st->item = p->signals[dc_below(p->nsignals)];
    st->has_within = dc_chance(45);
}

static void gen_step(CourseStep* st, Pool* p, uint32_t k) {
    static const uint32_t k_stops[] = { 0, GEAS_ERR_STATE, GEAS_ERR_TYPE, GEAS_ERR_NAME };
    uint32_t pick = dc_below(100);
    memset(st, 0, sizeof(*st));
    if (pick < 30) {
        st->kind = DC_CALL;
        st->item = next_pledge(p);
        st->is_question = dc_chance(40);
    } else if (pick < 46) {
        if (p->npledges - p->used >= 2) gen_together(st, p);
        else st->kind = DC_CALL, st->item = next_pledge(p);
    } else if (pick < 60) {
        gen_select(st, p);
    } else if (pick < 70) {
        gen_wait(st, p, 0);
    } else if (pick < 87) {
        gen_wait(st, p, 1);
    } else if (pick < 92) {
        st->kind = DC_LOOP;
        st->target = dc_below(k + 1);
        st->times = 1 + dc_below(2);
    } else if (pick < 95) {
        st->kind = DC_NOW;
    } else if (pick < 97 && k > 0) {
        st->kind = DC_HALT;
        st->status = k_stops[dc_below(4)];
    } else if (k > 0) {
        st->kind = DC_FAULT;
        st->item = dc_below(9);
        st->parts[0] = p->pledges[0];
    } else {
        gen_wait(st, p, 1);
    }
}

/* A step inside a lane: a call, a now, a wait on the lane's own frame, a
 * stop, which with no status answers SUSPENDED or a value no lane gives, or
 * a call off a lane's rules */
static void gen_lane_step(CourseStep* st, Pool* p) {
    static const uint32_t k_stops[] = { 0, GEAS_ERR_STATE, GEAS_ERR_TYPE, GEAS_ERR_NAME };
    uint32_t pick = dc_below(100);
    memset(st, 0, sizeof(*st));
    if (pick < 46) {
        st->kind = DC_CALL;
        st->item = next_pledge(p);
        st->is_question = dc_chance(45);
    } else if (pick < 54) {
        st->kind = DC_NOW;
    } else if (pick < 62) {
        gen_select(st, p);
    } else if (pick < 70) {
        gen_wait(st, p, 0);
    } else if (pick < 82) {
        gen_wait(st, p, 1);
    } else if (pick < 89) {
        st->kind = DC_HALT;
        st->status = k_stops[dc_below(4)];
        st->item = dc_below(2);
    } else {
        st->kind = DC_FAULT;
        st->item = dc_below(8);
        st->parts[0] = p->nsignals ? p->signals[0] : p->pledges[0];
    }
}

/* The fork at step k, two or three lanes of up to two steps each in the
 * steps that follow; answers how many steps the lanes take */
static uint32_t gen_fork(CourseShape* s, Pool* p, uint32_t k) {
    CourseStep* st = &s->steps[k];
    memset(st, 0, sizeof(*st));
    st->kind = DC_FORK;
    st->nparts = (uint8_t)(2 + dc_below(2));
    uint32_t room = s->nsteps - k - 1;
    uint32_t taken = 0;
    for (uint32_t j = 0; j < st->nparts; j++) {
        uint32_t len = dc_below((room - taken < 2 ? room - taken : 2) + 1);
        st->parts[j] = len;
        for (uint32_t i = 0; i < len; i++) {
            uint32_t g = k + 1 + taken + i;
            gen_lane_step(&s->steps[g], p);
            s->lane_of[g] = (uint8_t)(j + 1);
        }
        taken += len;
    }
    s->fork_at = k + 1;
    return taken;
}

/* A loop never lands inside a lane: one aimed there goes back to the fork */
static void aim_loop(CourseShape* s, CourseStep* st) {
    if (st->kind == DC_LOOP && s->lane_of[st->target]) st->target = s->fork_at - 1;
}

void dc_gen_course(CourseShape* s, uint64_t hash) {
    Pool p = pool_of(s);
    s->nsteps = 2 + dc_below(DC_STEPS - 1);
    s->fork_at = 0;
    memset(s->lane_of, 0, sizeof(s->lane_of));
    uint32_t fork_at = dc_chance(45) ? dc_below(s->nsteps - 1) : DC_STEPS;
    for (uint32_t k = 0; k < s->nsteps; k++) {
        if (k == fork_at) {
            k += gen_fork(s, &p, k);
            continue;
        }
        gen_step(&s->steps[k], &p, k);
        aim_loop(s, &s->steps[k]);
    }
    s->desc.course_fn = dc_bind_course(s);
    s->desc.course_nslots = s->nsteps * DC_STEP_SLOTS;
    s->desc.course_hash = hash;
}

/* ---- the shape ---- */

void dc_gen_shape(CourseShape* s, const char* prefix, uint32_t k, int has_course) {
    static const char* const k_sub_names[DC_SUBS] = { "SubA", "SubB" };
    memset(s, 0, sizeof(*s));
    snprintf(s->name, sizeof(s->name), "%s%u", prefix, k);
    GeasContractDesc* d = &s->desc;
    d->name = s->name;
    d->shape_hash = 0x3000 + k + ((uint64_t)(uint8_t)prefix[0] << 16);
    d->version = 1;
    d->nsubs = dc_below(DC_SUBS + 1);
    for (uint32_t i = 0; i < d->nsubs; i++) {
        s->subs[i] = dc_chance(15) ? NULL : k_sub_names[i];
        s->sub_flags[i] = dc_chance(35) ? GEAS_SUB_TRANSACTIONAL : 0;
    }
    d->subs = s->subs;
    d->sub_flags = s->sub_flags;
    gen_items(s);
    dc_gen_terms(s);
    dc_gen_remedies(s);
    gen_vows(s);
    if (dc_chance(20)) d->term_ms = 300 + dc_below(8) * 100;
    if (has_course) dc_gen_course(s, 0xC0000 + d->shape_hash);
    /* A remedy that undoes an item past the table, which no registrar takes */
    if (d->nremedies && dc_chance(3)) s->remedies[0].target = d->npledges + 1;
}

static void print_step(const CourseStep* st) {
    static const char* const k_kinds[DC_STEP_KINDS] = { "call", "together", "select", "sleep",
                                                        "await", "loop", "now", "halt", "fault",
                                                        "fork" };
    printf(" %s", k_kinds[st->kind]);
    if (st->kind == DC_FORK) {
        for (uint32_t j = 0; j < st->nparts; j++) printf("%c%u", j ? ',' : '(', st->parts[j]);
        printf(")");
        return;
    }
    if (st->kind == DC_CALL) printf("(%u%s)", st->item, st->is_question ? "?" : "");
    if (st->kind == DC_AWAIT) printf("(%u,%d,%lld)", st->item, st->has_within, (long long)st->ms);
    if (st->kind == DC_SLEEP) printf("(%lld)", (long long)st->ms);
    if (st->kind == DC_LOOP) printf("(%u,%u)", st->target, st->times);
    if (st->kind == DC_HALT || st->kind == DC_FAULT) printf("(%u)", st->kind == DC_HALT ? st->status : st->item);
    if (st->kind != DC_TOGETHER && st->kind != DC_SELECT) return;
    printf("(");
    for (uint32_t i = 0; i < st->nparts; i++) {
        if (st->kind == DC_SELECT && st->is_timeout[i]) printf(" t%lld", (long long)st->part_ms[i]);
        else printf(" %u", st->parts[i]);
    }
    printf(")");
}

void dc_register(GeasRuntime* rt, CourseShape* s) {
    const GeasContractDesc* d = &s->desc;
    GeasStatus st = geas_register_contract(rt, d);
    s->is_registered = st == GEAS_OK;
    printf("register %s v%u items %u subs %u remedies %u vows %u terms %u term %llu amends %u: %d\n",
           s->name, d->version, d->npledges, d->nsubs, d->nremedies, d->nvows, s->nterms,
           (unsigned long long)d->term_ms, d->namends, st);
    if (!d->course_fn) return;
    printf("course %s hash %llx:", s->name, (unsigned long long)d->course_hash);
    for (uint32_t k = 0; k < s->nsteps; k++) {
        if (s->lane_of[k]) printf(" L%u", s->lane_of[k] - 1);
        print_step(&s->steps[k]);
    }
    printf("\n");
}
