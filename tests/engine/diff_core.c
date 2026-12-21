/* diff_core: random host driven contracts through the public surface alone.
 * Random descriptors (vows, pledges, subcontracts, requirements lines, no
 * terms), bound and abstract bodies, then a random walk of host calls per
 * instance: sign with good and bad vows, fulfill with good and bad values,
 * Ok and Err and plain answers, repeated fulfillment, receipts, breaks from
 * the host and from a body, free, and every partial and state read. An event
 * hook prints every event and tries the calls a hook may not make. One host
 * thread and one worker, so the walk is fixed and its output must be the
 * recorded bytes, tests/engine/golden. Given a directory, the store backed walk
 * of diff_coretxn.c follows, its files under that directory.
 *
 *   diff_core [cases] [seed] [dir] */
#include "diff_core.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_CONTRACTS = 12, MAX_PLEDGES = 6, MAX_SUBS = 3, MAX_ATOMS = 4, MAX_OPS = 24 };

/* What a body answers, set by the host before each fulfillment */
enum Mode { M_OK, M_ERR, M_UNIT, M_PLAIN, M_TYPE, M_BREAK, M_CANCEL, M_NESTED, M_COUNT };

typedef struct Shape {
    char name[16];
    char pnames[MAX_PLEDGES][16];
    char qualified[MAX_PLEDGES][40];
    GeasPledgeDesc pledges[MAX_PLEDGES];
    GeasVowDesc vows[2];
    const char* subs[MAX_SUBS];
    GeasReqAtom atoms[MAX_ATOMS];
    GeasReqOp lines[3][32];
    GeasContractDesc desc;
} Shape;

static uint64_t g_state = 0x2545F4914F6CDD1Dull;
static GeasRuntime* g_rt;
static Shape g_shapes[MAX_CONTRACTS];
static uint32_t g_nshapes;
static GeasContract* g_live[64];
static uint32_t g_nlive;
static volatile int g_mode;
static int g_nested;
static int64_t g_user_tags[MAX_CONTRACTS * MAX_PLEDGES];
static const char* const k_sub_names[MAX_SUBS] = { "SubA", NULL, "SubC" };

GeasRuntime* dc_runtime(void) {
    return g_rt;
}

static uint64_t next_rand(void) {
    g_state ^= g_state >> 12;
    g_state ^= g_state << 25;
    g_state ^= g_state >> 27;
    return g_state * 0x2545F4914F6CDD1Dull;
}

static uint32_t below(uint32_t n) {
    return n ? (uint32_t)(next_rand() % n) : 0;
}

static int chance(uint32_t percent) {
    return below(100) < percent;
}

/* The instance's number in this run, -1 for one the run never saw */
static int inst_id(const GeasContract* c) {
    for (uint32_t i = 0; i < g_nlive; i++) {
        if (g_live[i] == c) return (int)i;
    }
    return -1;
}

static GeasValue int_val(int64_t i) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_INT;
    v.as.i = i;
    return v;
}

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

/* ---- bodies ---- */

static GeasStatus answer(void* ctx, int64_t tag, size_t nargs, GeasValue* out) {
    GeasValue payload = int_val(tag * 100 + (int64_t)nargs);
    switch (g_mode) {
    case M_OK: *out = result_of(ctx, 0, &payload); return GEAS_OK;
    case M_ERR: *out = result_of(ctx, 1, &payload); return GEAS_OK;
    case M_UNIT: *out = result_of(ctx, 0, NULL); return GEAS_OK;
    case M_PLAIN: *out = payload; return GEAS_OK;
    case M_TYPE: return GEAS_ERR_TYPE;
    case M_BREAK: {
        GeasStatus b = geas_contract_break(ctx);
        *out = int_val(b);
        return GEAS_OK;
    }
    case M_CANCEL: *out = int_val(geas_cancel_requested(ctx)); return GEAS_OK;
    default: break;
    }
    /* A nested fulfillment of the contract's first pledge, inline on the worker */
    if (g_nested) {
        *out = result_of(ctx, 0, &payload);
        return GEAS_OK;
    }
    g_nested = 1;
    g_mode = M_OK;
    GeasValue inner;
    GeasValue arg = int_val(1);
    GeasStatus st = geas_pledge_fulfill_sync(ctx, "p0", &arg, 1, NULL, 0, &inner);
    g_nested = 0;
    *out = result_of(ctx, st != GEAS_OK, &payload);
    return GEAS_OK;
}

static GeasStatus core_body(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    return answer(ctx, 1, nargs, out);
}

static GeasStatus core_user_body(void* user, void* ctx, const GeasValue* args, size_t nargs,
                                 GeasValue* out) {
    (void)args;
    return answer(ctx, *(int64_t*)user, nargs, out);
}

/* ---- the event hook ---- */

static void on_event(void* user, const GeasEvent* e) {
    (void)user;
    printf("  ev #%d %s kind %u item %s %u->%u seq %" PRIu64 " state %d", inst_id(e->instance),
           e->contract ? e->contract : "-", e->kind, e->item ? e->item : "-", e->old_state,
           e->new_state, e->seq, geas_contract_state(e->instance));
    /* The calls a hook may not make on its own instance, tried on a fixed
     * share of events so the walk stays the same */
    if (e->seq % 3 == 0) {
        GeasValue out;
        GeasValue arg = int_val(0);
        printf(" fulfill %d", geas_pledge_fulfill_sync(e->instance, "p0", &arg, 1, NULL, 0, &out));
        GeasStatus b = geas_contract_break(e->instance);
        printf(" break %d free %d", b, geas_contract_free(e->instance));
        printf(" receipt %s", geas_pledge_fulfill(e->instance, "p0", &arg, 1, NULL, 0) ? "made" : "none");
    }
    printf(" partial %zu/%zu/%zu\n", geas_partial_count(e->instance, GEAS_ITEM_FULFILLED),
           geas_partial_count(e->instance, GEAS_ITEM_PENDING),
           geas_partial_count(e->instance, GEAS_ITEM_BROKEN));
}

/* ---- descriptors ---- */

/* One random well formed postfix program, depth levels at most */
static uint32_t gen_expr(GeasReqOp* ops, uint32_t n, uint32_t cap, uint32_t natoms, int depth) {
    uint32_t pick = depth > 0 ? below(4) : 0;
    if (n + 3 > cap) pick = 0;
    if (pick == 0) {
        ops[n++] = (GeasReqOp){ GEAS_REQ_ATOM, (uint8_t)below(natoms + (chance(5) ? 1 : 0)) };
        return n;
    }
    n = gen_expr(ops, n, cap, natoms, depth - 1);
    if (pick == 1) {
        ops[n++] = (GeasReqOp){ GEAS_REQ_NOT, 0 };
        return n;
    }
    n = gen_expr(ops, n, cap, natoms, depth - 1);
    ops[n++] = (GeasReqOp){ (uint8_t)(pick == 2 ? GEAS_REQ_AND : GEAS_REQ_OR), 0 };
    return n;
}

/* A line, sometimes empty and sometimes malformed */
static uint32_t gen_line(GeasReqOp* ops, uint32_t natoms) {
    if (chance(20)) return 0;
    uint32_t n = gen_expr(ops, 0, 30, natoms, 3);
    if (chance(5)) ops[n++] = (GeasReqOp){ GEAS_REQ_AND, 0 };
    else if (chance(5)) ops[n++] = (GeasReqOp){ 9, 0 };
    return n;
}

static void gen_atoms(Shape* s, uint32_t npledges, uint32_t nsubs) {
    GeasContractDesc* d = &s->desc;
    d->natoms = 1 + below(MAX_ATOMS);
    for (uint32_t a = 0; a < d->natoms; a++) {
        int is_sub = nsubs > 0 && chance(40);
        s->atoms[a] = (GeasReqAtom){ "atom", (uint32_t)(chance(25) ? GEAS_ATOM_BROKEN : GEAS_ATOM_FULFILLED),
                                     is_sub ? (int32_t)below(nsubs) : -1,
                                     is_sub ? -1 : (int32_t)below(npledges + 1) };
    }
    d->atoms = s->atoms;
    d->has_reqs = chance(80);
    d->nfulfill = gen_line(s->lines[0], d->natoms);
    d->npartial = gen_line(s->lines[1], d->natoms);
    d->nbreak = gen_line(s->lines[2], d->natoms);
    d->req_fulfill = s->lines[0];
    d->req_partial = s->lines[1];
    d->req_break = s->lines[2];
}

static void gen_pledges(Shape* s, uint32_t k, uint32_t nsubs) {
    GeasContractDesc* d = &s->desc;
    d->npledges = 1 + below(MAX_PLEDGES);
    for (uint32_t i = 0; i < d->npledges; i++) {
        snprintf(s->pnames[i], sizeof(s->pnames[i]), "p%u", i);
        snprintf(s->qualified[i], sizeof(s->qualified[i]), "%.15s.p%u", s->name, i);
        int32_t sub = nsubs > 0 && chance(60) ? (int32_t)below(nsubs) : -1;
        if (chance(5)) sub = (int32_t)nsubs + 2;
        s->pledges[i] = (GeasPledgeDesc){ s->pnames[i], NULL, below(3),
                                          chance(70) ? core_body : NULL, sub };
        g_user_tags[k * MAX_PLEDGES + i] = (int64_t)(k * 10 + i + 2);
    }
    d->pledges = s->pledges;
}

static void gen_vows(Shape* s) {
    GeasContractDesc* d = &s->desc;
    d->nvows = below(3);
    for (uint32_t v = 0; v < d->nvows; v++) {
        s->vows[v].name = v == 0 ? "limit" : "label";
        s->vows[v].ty = v == 0 ? GEAS_TY_INT : GEAS_TY_STRING;
        s->vows[v].has_default = chance(60);
        if (v == 0) s->vows[v].default_value = int_val(7);
        else {
            s->vows[v].default_value.ty = GEAS_TY_STRING;
            s->vows[v].default_value.as.s.ptr = (uint8_t*)"dflt";
            s->vows[v].default_value.as.s.len = 4;
        }
    }
    d->vows = s->vows;
}

static void gen_shape(uint32_t k) {
    Shape* s = &g_shapes[k];
    memset(s, 0, sizeof(*s));
    snprintf(s->name, sizeof(s->name), "Core%u", k);
    uint32_t nsubs = below(MAX_SUBS + 1);
    for (uint32_t i = 0; i < nsubs; i++) s->subs[i] = k_sub_names[i];
    s->desc.name = s->name;
    s->desc.shape_hash = 0x1000 + k;
    s->desc.version = 1;
    s->desc.nsubs = nsubs;
    s->desc.subs = s->subs;
    gen_pledges(s, k, nsubs);
    gen_vows(s);
    if (chance(70)) gen_atoms(s, s->desc.npledges, nsubs);
    printf("register %s pledges %u subs %u vows %u atoms %u lines %u/%u/%u: %d\n", s->name,
           s->desc.npledges, nsubs, s->desc.nvows, s->desc.natoms, s->desc.nfulfill,
           s->desc.npartial, s->desc.nbreak, geas_register_contract(g_rt, &s->desc));
}

/* Binds most abstract pledges, through a plain body or a user one, and a
 * few names nothing declares */
static void bind_shapes(void) {
    for (uint32_t k = 0; k < g_nshapes; k++) {
        Shape* s = &g_shapes[k];
        for (uint32_t i = 0; i < s->desc.npledges; i++) {
            if (s->pledges[i].fn && !chance(15)) continue;
            if (chance(8)) continue;
            GeasStatus st = chance(50)
                ? geas_pledge_bind(g_rt, s->qualified[i], core_body)
                : geas_pledge_bind_user(g_rt, s->qualified[i], core_user_body,
                                        &g_user_tags[k * MAX_PLEDGES + i]);
            printf("bind %s: %d\n", s->qualified[i], st);
        }
    }
    printf("bind unknown: %d %d\n", geas_pledge_bind(g_rt, "Core0.nothing", core_body),
           geas_pledge_bind(g_rt, "NoSuch.p0", core_body));
}

/* ---- the walk ---- */

static GeasVowBinding g_bind[3];

/* Good, missing, mistyped, unknown, and unnamed vow overrides */
static size_t gen_vow_binding(const Shape* s) {
    size_t n = 0;
    for (uint32_t v = 0; v < s->desc.nvows; v++) {
        if (chance(40)) continue;
        g_bind[n].name = s->vows[v].name;
        g_bind[n].value = s->vows[v].default_value;
        if (v == 0 && chance(70)) g_bind[n].value = int_val((int64_t)below(50));
        if (chance(10)) g_bind[n].value = int_val(3);
        n++;
    }
    if (chance(6)) g_bind[n++] = (GeasVowBinding){ chance(50) ? "nope" : NULL, int_val(1) };
    return n;
}

static void print_vows(GeasContract* c, const Shape* s) {
    for (uint32_t v = 0; v < s->desc.nvows; v++) {
        const GeasValue* r = geas_vow_ref(c, s->vows[v].name);
        if (!r) printf(" %s=none", s->vows[v].name);
        else if (r->ty == GEAS_TY_INT) printf(" %s=%" PRId64, s->vows[v].name, r->as.i);
        else printf(" %s='%.*s'", s->vows[v].name, (int)r->as.s.len, (const char*)r->as.s.ptr);
    }
    printf(" ghost=%s\n", geas_vow_ref(c, "ghost") ? "some" : "none");
}

static GeasContract* sign_one(const Shape** shape) {
    uint32_t k = below(g_nshapes + 1);
    if (k == g_nshapes) {
        GeasContract* c = NULL;
        printf("sign NoSuch: %d\n", geas_contract_sign(g_rt, "NoSuch", NULL, 0, 0, &c));
        return NULL;
    }
    const Shape* s = &g_shapes[k];
    size_t n = gen_vow_binding(s);
    uint64_t hash = chance(5) ? 0xBAD : (chance(50) ? s->desc.shape_hash : 0);
    GeasContract* c = NULL;
    GeasStatus st = geas_contract_sign(g_rt, s->name, g_bind, n, hash, &c);
    if (st == GEAS_OK && g_nlive < 64) g_live[g_nlive++] = c;
    printf("sign %s vows %zu: %d #%d", s->name, n, st, st == GEAS_OK ? inst_id(c) : -1);
    if (st != GEAS_OK) {
        printf("\n");
        return NULL;
    }
    printf(" state %d hash %" PRIx64 " rt %d", geas_contract_state(c), geas_contract_hash(c),
           geas_instance_runtime(c) == g_rt);
    print_vows(c, s);
    *shape = s;
    return c;
}

static void print_value(const GeasValue* v) {
    if (v->ty == GEAS_TY_RESULT) {
        const GeasValue* in = v->as.box;
        printf("%s(%" PRId64 ")", v->tag ? "Err" : "Ok", in ? in->as.i : -1);
    } else if (v->ty == GEAS_TY_INT) {
        printf("%" PRId64, v->as.i);
    } else {
        printf("ty%u", v->ty);
    }
}

/* Arguments to a pledge: the right count, a wrong count, or a String that
 * is not UTF-8 */
static size_t gen_args(const Shape* s, uint32_t p, GeasValue* args) {
    size_t n = p < s->desc.npledges ? s->pledges[p].nargs : 1;
    if (chance(6)) n = (n + 1) % 3;
    for (size_t i = 0; i < n; i++) args[i] = int_val((int64_t)i);
    if (n > 0 && chance(6)) {
        args[0].ty = GEAS_TY_STRING;
        args[0].as.s.ptr = (uint8_t*)"\xC1\xBF";
        args[0].as.s.len = 2;
    }
    return n;
}

static void op_fulfill(GeasContract* c, const Shape* s) {
    uint32_t p = below(s->desc.npledges + 1);
    char name[8];
    snprintf(name, sizeof(name), "p%u", p);
    GeasValue args[4];
    size_t n = gen_args(s, p, args);
    g_mode = (int)below(M_COUNT);
    GeasValue out;
    memset(&out, 0, sizeof(out));
    printf("fulfill %s nargs %zu mode %d\n", name, n, g_mode);
    if (chance(50)) {
        GeasStatus st = geas_pledge_fulfill_sync(c, name, args, n, NULL, 0, &out);
        printf(" sync %d value ", st);
    } else {
        GeasFuture* f = geas_pledge_fulfill(c, name, args, n, NULL, 0);
        GeasStatus st = geas_future_wait(f, &out);
        int ready = 0;
        GeasStatus polled = geas_future_poll(f, &ready);
        GeasValue again;
        printf(" wait %d poll %d ready %d again %d", st, polled, ready, geas_future_wait(f, &again));
        printf(" release %d value ", geas_future_release(f));
    }
    print_value(&out);
    printf(" state %d\n", geas_contract_state(c));
}

static void op_partial(GeasContract* c) {
    printf("partial");
    for (int k = GEAS_ITEM_PENDING; k <= GEAS_ITEM_BROKEN; k++) {
        size_t n = geas_partial_count(c, (GeasItemState)k);
        printf(" [%d:", k);
        for (size_t i = 0; i <= n; i++) {
            const char* nm = geas_partial_name(c, (GeasItemState)k, i);
            printf(" %s", nm ? nm : "-");
        }
        printf("]");
    }
    size_t ne = geas_partial_nerrors(c);
    printf(" errors %zu", ne);
    for (size_t i = 0; i <= ne; i++) {
        const char* nm = NULL;
        const GeasValue* err = NULL;
        GeasStatus st = geas_partial_error(c, i, &nm, &err);
        printf(" (%d %s %" PRId64 ")", st, nm ? nm : "-", err ? err->as.i : -1);
    }
    printf(" lapsed %d %d term %d remedy %d %zu %s %d %d\n", geas_partial_lapsed(c, "p0"),
           geas_partial_lapsed(c, "SubA"), geas_contract_term_lapsed(c), geas_remedy_state(c, "r"),
           geas_partial_remedy_count(c), geas_partial_remedy_name(c, 0) ? "name" : "-",
           geas_partial_remedy_status(c, 0), geas_partial_remedy_lapsed(c, 0));
}

static void print_names(const GeasValue* list) {
    printf(" [");
    for (size_t i = 0; i < list->as.list.len; i++) {
        const GeasValue* e = &((const GeasValue*)list->as.list.data)[i];
        printf("%s%.*s", i ? "," : "", (int)e->as.s.len, (const char*)e->as.s.ptr);
    }
    printf("]");
}

static void op_partial_value(GeasContract* c) {
    GeasValue v;
    GeasStatus st = geas_partial_value(c, c, &v);
    printf("partial value %d", st);
    if (st == GEAS_OK && v.ty == GEAS_TY_RECORD && v.as.list.len == 4) {
        const GeasValue* f = v.as.list.data;
        printf(" %.*s", (int)f[0].as.s.len, (const char*)f[0].as.s.ptr);
        for (int i = 1; i < 4; i++) print_names(&f[i]);
    }
    GeasValue sv;
    printf(" state value %d", geas_state_value_into(c, &sv));
    printf(" %.*s\n", (int)sv.as.s.len, (const char*)sv.as.s.ptr);
}

static void op_cancel(GeasContract* c) {
    GeasStatus st = geas_contract_request_cancel(c);
    printf("cancel %d requested %d\n", st, geas_cancel_requested(c));
}

static void op_break(GeasContract* c) {
    GeasStatus st = geas_contract_break(c);
    printf("break %d state %d\n", st, geas_contract_state(c));
}

/* One instance's walk; answers 1 when the handle was freed */
static int walk(GeasContract* c, const Shape* s) {
    uint32_t nops = 1 + below(MAX_OPS);
    for (uint32_t i = 0; i < nops; i++) {
        uint32_t op = below(100);
        if (op < 50) op_fulfill(c, s);
        else if (op < 62) op_partial(c);
        else if (op < 70) op_partial_value(c);
        else if (op < 76) printf("state %d\n", geas_contract_state(c));
        else if (op < 80) op_cancel(c);
        else if (op < 90) op_break(c);
        else {
            GeasStatus st = geas_contract_free(c);
            printf("free %d\n", st);
            if (st == GEAS_OK) return 1;
        }
    }
    return 0;
}

static void run_case(uint32_t i) {
    printf("case %u\n", i);
    const Shape* s = NULL;
    GeasContract* c = sign_one(&s);
    if (!c) return;
    if (walk(c, s)) {
        g_live[inst_id(c)] = NULL;
        return;
    }
    if (chance(60)) {
        GeasStatus b = geas_contract_break(c);
        printf("end break %d free %d\n", b, geas_contract_free(c));
        g_live[inst_id(c)] = NULL;
    }
}

static void null_probes(void) {
    GeasValue out;
    int ready;
    printf("null %d %d %d %d %d %d %d %s %d\n", geas_contract_break(NULL), geas_contract_free(NULL),
           geas_pledge_fulfill_sync(NULL, "p0", NULL, 0, NULL, 0, &out),
           geas_future_wait(NULL, &out), geas_future_release(NULL), geas_future_poll(NULL, &ready),
           geas_cancel_requested(NULL), geas_pledge_fulfill(NULL, "p0", NULL, 0, NULL, 0) ? "f" : "-",
           geas_runtime_set_event_hook(NULL, on_event, NULL));
    printf("null partial %zu %zu %d %d %d\n", geas_partial_count(NULL, GEAS_ITEM_PENDING),
           geas_partial_nerrors(NULL), geas_partial_error(NULL, 0, NULL, NULL),
           geas_partial_value(NULL, NULL, &out), geas_partial_remedy_status(NULL, 0));
    printf("null bind %d %d\n", geas_pledge_bind(g_rt, NULL, core_body),
           geas_pledge_bind_user(g_rt, "Core0.p0", NULL, NULL));
}

int main(int argc, char** argv) {
    uint32_t cases = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 10) : 600;
    uint64_t seed = argc > 2 ? strtoull(argv[2], NULL, 10) : 0;
    g_state ^= seed;
    GeasRuntimeConfig cfg = { .max_threads = 1 };
    if (geas_runtime_init(&cfg, &g_rt) != GEAS_OK) return 2;
    setvbuf(stdout, NULL, _IOFBF, 1 << 16);
    printf("hook %d\n", geas_runtime_set_event_hook(g_rt, on_event, NULL));
    g_nshapes = 4 + below(MAX_CONTRACTS - 3);
    for (uint32_t k = 0; k < g_nshapes; k++) gen_shape(k);
    bind_shapes();
    if (argc > 3) dct_register(argv[3], seed);
    GeasStatus frozen = geas_runtime_freeze(g_rt);
    printf("freeze %d bind after %d\n", frozen, geas_pledge_bind(g_rt, "Core0.p0", core_body));
    null_probes();
    for (uint32_t i = 0; i < cases; i++) {
        run_case(i);
        if (g_nlive == 64) {
            for (uint32_t j = 0; j < g_nlive; j++) {
                if (!g_live[j]) continue;
                GeasStatus b = geas_contract_break(g_live[j]);
                printf("sweep #%u break %d free %d\n", j, b, geas_contract_free(g_live[j]));
            }
            g_nlive = 0;
        }
    }
    dct_run(cases / 3);
    geas_runtime_shutdown(g_rt);
    printf("done\n");
    return 0;
}
