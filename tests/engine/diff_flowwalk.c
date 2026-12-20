/* diff_flowwalk: the ops a workflow walk draws from, shared by diff_flow and
 * cross_flow. The seeded generator, the clock the walk moves by hand, the
 * scripted pledge and remedy bodies, the event hook, and every read, each
 * printed as text.
 *
 * A wait on a receipt ticks when it wins a try of the instance lock, so a
 * clock moved by a body or a retry wait on the worker while the host sits in
 * that wait would lapse an item on whichever thread ticked first, which the
 * scheduler decides. A synchronous fulfillment holds the worker's time aside
 * and the host adds it once the fulfillment returns. A pooled one shares the
 * clock with the worker, so deadlines lapse between attempts and during the
 * waits, and the host polls the receipt until it is done before it waits,
 * so the worker is the only thread that ticks until the outcome is out */
#include "diff_flow.h"

#include <inttypes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static const uint64_t k_seed_base = 0x9E3779B97F4A7C15ull;
static uint64_t g_state = 0x9E3779B97F4A7C15ull;
static GeasRuntime* g_rt;
static atomic_llong g_now;
static atomic_llong g_held_ms;
static pthread_t g_host;
static atomic_int g_is_clock_shared;
static GeasContract* g_current;
static GeasContract* g_beside;

/* How the next fulfillment's bodies answer: fail_left failures of
 * fail_kind, then the final answer, each attempt moving the clock */
typedef struct Script {
    int fail_left;
    int fail_kind;
    int final;
    int64_t step_ms;
} Script;

static Script g_pledge;
static Script g_remedy;

/* The call df_inside left for a body or a wait to make */
static int g_inside_where;
static const char* g_inside_dsn;
static const char* g_inside_key;

void df_seed(uint64_t seed) {
    g_state = k_seed_base ^ seed;
    if (g_state == 0) g_state = k_seed_base;
}

static uint64_t next_rand(void) {
    g_state ^= g_state >> 12;
    g_state ^= g_state << 25;
    g_state ^= g_state >> 27;
    return g_state * 0x2545F4914F6CDD1Dull;
}

uint32_t df_below(uint32_t n) {
    return n ? (uint32_t)(next_rand() % n) : 0;
}

int df_chance(uint32_t percent) {
    return df_below(100) < percent;
}

/* ---- the clock ---- */

static int64_t clock_now(void* user) {
    (void)user;
    return atomic_load(&g_now);
}

long long df_now(void) {
    return atomic_load(&g_now);
}

void df_clock_set(long long ms) {
    atomic_store(&g_now, ms);
}

/* Moves the clock on the host thread, and on the worker while a pooled
 * fulfillment shares it, and otherwise holds the worker's time aside */
static void clock_move(int64_t ms) {
    int is_host = pthread_equal(pthread_self(), g_host);
    if (is_host || atomic_load(&g_is_clock_shared)) atomic_fetch_add(&g_now, (long long)ms);
    else atomic_fetch_add(&g_held_ms, (long long)ms);
}

/* The time the worker held aside, added once the fulfillment returned */
static void clock_release(void) {
    long long held = atomic_exchange(&g_held_ms, 0);
    if (held == 0) return;
    atomic_fetch_add(&g_now, held);
    printf("  held %lld now %lld\n", held, atomic_load(&g_now));
}

/* ---- the call from inside ---- */

void df_inside(int where, const char* dsn, const char* key) {
    g_inside_where = where;
    g_inside_dsn = dsn;
    g_inside_key = key;
}

int df_inside_pending(void) {
    return g_inside_where != DF_IN_NONE;
}

/* Makes the armed call when this is the place it was armed for, once */
static void inside_fire(int where, GeasContract* c) {
    if (g_inside_where != where || !c) return;
    g_inside_where = DF_IN_NONE;
    if (where == DF_IN_BODY_RELEASE) {
        printf("  inside %d release %d\n", where, geas_contract_release(c));
        return;
    }
    printf("  inside %d park %d state %d\n", where,
           geas_instance_park(c, g_inside_dsn, g_inside_key), geas_contract_state(c));
}

static void clock_sleep(void* user, uint64_t ms) {
    (void)user;
    clock_move((int64_t)ms);
    printf("  sleep %" PRIu64 " now %lld\n", ms, atomic_load(&g_now));
    inside_fire(DF_IN_SLEEP, g_current);
}

/* ---- the bodies ---- */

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

/* kind 0 a status, 1 and 2 an Err of variant 0 and 1, 3 an Err that is
 * no sum, 4 Ok with an Int, 5 Ok with Unit */
static GeasStatus scripted(void* ctx, int kind, int64_t tag, GeasValue* out) {
    GeasValue sum;
    memset(&sum, 0, sizeof(sum));
    sum.ty = GEAS_TY_SUM;
    sum.tag = (uint32_t)(kind - 1);
    GeasValue plain = int_val(tag);
    switch (kind) {
    case 0: return GEAS_ERR_TYPE;
    case 1:
    case 2: *out = result_of(ctx, 1, &sum); return GEAS_OK;
    case 3: *out = result_of(ctx, 1, &plain); return GEAS_OK;
    case 4: *out = result_of(ctx, 0, &plain); return GEAS_OK;
    default: *out = result_of(ctx, 0, NULL); return GEAS_OK;
    }
}

static GeasStatus play(Script* s, void* ctx, int64_t tag, GeasValue* out) {
    clock_move(s->step_ms);
    if (s->fail_left > 0) {
        s->fail_left--;
        return scripted(ctx, s->fail_kind, tag, out);
    }
    return scripted(ctx, s->final, tag, out);
}

GeasStatus df_body(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    printf("  body nargs %zu arg %" PRId64 " at %lld cancel %d\n", nargs,
           nargs ? args[0].as.i : -1, atomic_load(&g_now), geas_cancel_requested(ctx));
    inside_fire(DF_IN_BODY, ctx);
    inside_fire(DF_IN_BODY_RELEASE, ctx);
    return play(&g_pledge, ctx, 40 + (int64_t)nargs, out);
}

GeasStatus df_remedy(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    int64_t arg = nargs && args[0].ty == GEAS_TY_INT ? args[0].as.i : -1;
    printf("  remedy nargs %zu arg %" PRId64 " ty %u at %lld cancel %d\n", nargs, arg,
           nargs ? args[0].ty : 0, atomic_load(&g_now), geas_cancel_requested(ctx));
    inside_fire(DF_IN_REMEDY, ctx);
    return play(&g_remedy, ctx, 70, out);
}

/* ---- the hook ---- */

void df_follow(GeasContract* own, GeasContract* beside) {
    g_current = own;
    g_beside = beside;
}

static void on_event(void* user, const GeasEvent* e) {
    (void)user;
    int own = e->instance == g_current ? 1 : (g_beside && e->instance == g_beside) ? 2 : 0;
    printf("  ev %s kind %u item %s %u->%u at %" PRId64 " seq %" PRIu64 " own %d\n",
           e->contract ? e->contract : "-", e->kind, e->item ? e->item : "-", e->old_state,
           e->new_state, e->at_ms, e->seq, own);
}

GeasRuntime* df_start(void) {
    atomic_store(&g_now, 1000);
    g_host = pthread_self();
    GeasRuntimeConfig cfg = { .max_threads = 1 };
    if (geas_runtime_init(&cfg, &g_rt) != GEAS_OK) return NULL;
    setvbuf(stdout, NULL, _IOFBF, 1 << 16);
    printf("hook %d clock %d\n", geas_runtime_set_event_hook(g_rt, on_event, NULL),
           geas_runtime_set_clock(g_rt, clock_now, clock_sleep, NULL));
    return g_rt;
}

/* ---- reads ---- */

static void print_value(const GeasValue* v) {
    if (!v) printf(" none");
    else if (v->ty == GEAS_TY_SUM) printf(" sum%u", v->tag);
    else if (v->ty == GEAS_TY_INT) printf(" %" PRId64, v->as.i);
    else if (v->ty == GEAS_TY_RESULT) printf(" %s", v->tag ? "Err" : "Ok"), print_value(v->as.box);
    else printf(" ty%u", v->ty);
}

static void read_items(GeasContract* c, const FlowShape* s) {
    printf(" lapsed");
    for (uint32_t i = 0; i < s->desc.npledges; i++) printf(" %d", geas_partial_lapsed(c, s->item_names[i]));
    for (uint32_t k = 0; k < s->desc.nsubs; k++) printf(" %d", geas_partial_lapsed(c, s->subs[k]));
    printf(" | %d term %d remedies", geas_partial_lapsed(c, "ghost"), geas_contract_term_lapsed(c));
    for (uint32_t r = 0; r < s->desc.nremedies; r++) printf(" %d", geas_remedy_state(c, s->remedy_names[r]));
    size_t nr = geas_partial_remedy_count(c);
    printf(" failed %zu", nr);
    for (size_t i = 0; i <= nr; i++) {
        const char* name = geas_partial_remedy_name(c, i);
        const GeasValue* err = NULL;
        GeasStatus st = geas_partial_remedy_error(c, i, &err);
        printf(" (%s %d %d %d", name ? name : "-", geas_partial_remedy_status(c, i),
               geas_partial_remedy_lapsed(c, i), st);
        print_value(err);
        printf(")");
    }
}

void df_op_partial(GeasContract* c, const FlowShape* s) {
    printf("partial state %d", geas_contract_state(c));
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
        printf(" (%d %s", st, nm ? nm : "-");
        print_value(err);
        printf(")");
    }
    read_items(c, s);
    printf("\n");
}

/* ---- the ops ---- */

static void gen_script(Script* s) {
    s->fail_left = df_chance(50) ? (int)df_below(4) : 0;
    s->fail_kind = (int)df_below(4);
    s->final = df_chance(70) ? 4 + (int)df_below(2) : (int)df_below(4);
    s->step_ms = df_chance(30) ? (int64_t)df_below(6) * 10 : 0;
}

static size_t gen_args(const FlowShape* s, uint32_t i, GeasValue* args) {
    size_t n = i < s->desc.npledges ? s->pledges[i].nargs : 1;
    if (df_chance(8)) n = (n + 1) % 3;
    for (size_t a = 0; a < n; a++) args[a] = int_val((int64_t)(a + 5));
    return n;
}

static const char* item_name(const FlowShape* s, uint32_t i) {
    return i < s->desc.npledges ? s->item_names[i] : "ghost";
}

/* A pooled fulfillment on the shared clock, waited once the worker is done */
static GeasStatus fulfill_pooled(GeasContract* c, const char* name, const GeasValue* args,
                                 size_t n, GeasValue* out) {
    atomic_store(&g_is_clock_shared, 1);
    GeasFuture* f = geas_pledge_fulfill(c, name, args, n, NULL, 0);
    int is_ready = 0;
    while (f && geas_future_poll(f, &is_ready) == GEAS_OK && !is_ready) {
        struct timespec pause = { 0, 20000 };
        nanosleep(&pause, NULL);
    }
    atomic_store(&g_is_clock_shared, 0);
    GeasStatus st = geas_future_wait(f, out);
    printf(" release %d", geas_future_release(f));
    return st;
}

void df_op_fulfill(GeasContract* c, const FlowShape* s) {
    uint32_t i = df_below(s->desc.npledges + 1);
    GeasValue args[3];
    size_t n = gen_args(s, i, args);
    gen_script(&g_pledge);
    gen_script(&g_remedy);
    printf("fulfill %s nargs %zu fails %d kind %d final %d step %" PRId64 " at %lld\n",
           item_name(s, i), n, g_pledge.fail_left, g_pledge.fail_kind, g_pledge.final,
           g_pledge.step_ms, atomic_load(&g_now));
    GeasValue out;
    memset(&out, 0, sizeof(out));
    GeasStatus st;
    if (df_chance(70)) {
        st = geas_pledge_fulfill_sync(c, item_name(s, i), args, n, NULL, 0, &out);
    } else {
        st = fulfill_pooled(c, item_name(s, i), args, n, &out);
    }
    printf(" status %d value", st);
    print_value(st == GEAS_OK ? &out : NULL);
    printf(" state %d at %lld\n", geas_contract_state(c), atomic_load(&g_now));
    clock_release();
}

/* Every item in declaration order, each pledge answering Ok at once and
 * each signal delivered with the arguments it declares */
void df_op_settle(GeasContract* c, const FlowShape* s) {
    static const Script k_ok = { 0, 0, 4, 0 };
    GeasValue args[3] = { int_val(5), int_val(6), int_val(7) };
    printf("settle at %lld:", atomic_load(&g_now));
    for (uint32_t i = 0; i < s->desc.npledges; i++) {
        GeasValue out;
        size_t n = s->pledges[i].nargs;
        g_pledge = k_ok;
        g_remedy = k_ok;
        GeasStatus st = s->kinds[i] == GEAS_KIND_SIGNAL
            ? geas_signal(c, s->item_names[i], args, n)
            : geas_pledge_fulfill_sync(c, s->item_names[i], args, n, NULL, 0, &out);
        printf(" %s %d", s->item_names[i], st);
    }
    printf(" state %d\n", geas_contract_state(c));
    clock_release();
}

void df_op_signal(GeasContract* c, const FlowShape* s) {
    uint32_t i = df_below(s->desc.npledges + 1);
    GeasValue args[3];
    size_t n = gen_args(s, i, args);
    gen_script(&g_remedy);
    GeasStatus st = geas_signal(c, item_name(s, i), args, n);
    printf("signal %s nargs %zu: %d state %d\n", item_name(s, i), n, st, geas_contract_state(c));
}

void df_op_payload(GeasContract* c, const FlowShape* s) {
    uint32_t i = df_below(s->desc.npledges + 1);
    const GeasValue* payload = NULL;
    GeasStatus st = geas_signal_payload(c, item_name(s, i), &payload);
    printf("payload %s: %d", item_name(s, i), st);
    if (payload && payload->ty == GEAS_TY_TUPLE) printf(" tuple %" PRIu64, payload->as.list.len);
    else print_value(payload);
    printf("\n");
}

void df_op_clock(GeasContract* c) {
    int64_t step = (int64_t)df_below(30) * 10;
    atomic_fetch_add(&g_now, (long long)step);
    gen_script(&g_remedy);
    int pick = (int)df_below(3);
    GeasStatus st = pick == 0 ? geas_instance_tick(c) : pick == 1 ? geas_runtime_tick(g_rt) : GEAS_OK;
    printf("clock +%" PRId64 " now %lld tick %d: %d state %d\n", step, atomic_load(&g_now), pick,
           st, geas_contract_state(c));
}

void df_op_cancel(GeasContract* c) {
    printf("cancel %d requested %d\n", geas_contract_request_cancel(c), geas_cancel_requested(c));
}

void df_op_break(GeasContract* c) {
    gen_script(&g_remedy);
    printf("break remedies fail %d kind %d final %d step %" PRId64 "\n", g_remedy.fail_left,
           g_remedy.fail_kind, g_remedy.final, g_remedy.step_ms);
    GeasStatus st = geas_contract_break(c);
    printf(" break %d state %d at %lld\n", st, geas_contract_state(c), atomic_load(&g_now));
}
