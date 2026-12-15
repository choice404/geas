/* diff_core's store backed walk: contracts with a schema and a dsn vow,
 * their pledges grouped into transactional and plain subcontracts and loose
 * ones, every body writing a row through the instance before it answers. A
 * case signs one against a fresh SQLite file (or a dsn that is missing, of
 * the wrong type, dead, or a table of another shape), then runs a random
 * walk of fulfillments whose answers decide each episode: every pledge Ok
 * commits it, an Err, a refused answer, or a failed write rolls it back
 * midway, and a break from the host or from a body before the last pledge
 * rolls it back as well. Every step prints the rows the instance sees, and
 * every case ends by reading the file through a connection of its own, so
 * what each engine left durable is compared row for row. Its own seed, so
 * the walk diff_core already runs is unchanged */
#include "diff_core.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <geas/geas_store.h>

enum { TXN_SHAPES = 4, TXN_PLEDGES = 5, TXN_COLS = 2 };

/* What a body does, set by the host before each fulfillment */
enum TxnMode { T_OK, T_ERR, T_TYPE, T_DUP, T_BREAK, T_COUNT };

typedef struct TxnShape {
    char name[16];
    char pnames[TXN_PLEDGES][12];
    char qualified[TXN_PLEDGES][32];
    GeasPledgeDesc pledges[TXN_PLEDGES];
    const char* subs[2];
    uint8_t flags[2];
    GeasVowDesc vow;
    GeasContractDesc desc;
} TxnShape;

static uint64_t t_state = 0x9E3779B97F4A7C15ull;
static TxnShape t_shapes[TXN_SHAPES];
static GeasSchemaCol t_cols[TXN_COLS] = { { "id", GEAS_TY_INT }, { "tag", GEAS_TY_INT } };
static GeasSchemaDesc t_schema = { "rows", TXN_COLS, t_cols };
static int t_mode;
static int64_t t_next_id;
static const char* t_dir;

static uint32_t t_below(uint32_t n) {
    t_state ^= t_state >> 12;
    t_state ^= t_state << 25;
    t_state ^= t_state >> 27;
    return n ? (uint32_t)((t_state * 0x2545F4914F6CDD1Dull) % n) : 0;
}

static int t_chance(uint32_t percent) {
    return t_below(100) < percent;
}

static GeasValue t_int(int64_t i) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_INT;
    v.as.i = i;
    return v;
}

/* ---- the body ---- */

/* One row on the instance heap: id, and the tag the pledge carries */
static GeasStatus write_row(void* ctx, int64_t id, int64_t tag) {
    GeasValue* fields = (GeasValue*)geas_bytes(ctx, TXN_COLS * sizeof(GeasValue));
    if (!fields) return GEAS_ERR_OOM;
    fields[0] = t_int(id);
    fields[1] = t_int(tag);
    GeasValue row;
    memset(&row, 0, sizeof(row));
    row.ty = GEAS_TY_RECORD;
    row.as.list.data = fields;
    row.as.list.len = TXN_COLS;
    row.as.list.cap = TXN_COLS;
    GeasValue out;
    return geas_store_insert(ctx, &t_schema, &row, &out);
}

static GeasStatus txn_body(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)args;
    int64_t id = t_mode == T_DUP ? t_next_id : ++t_next_id;
    GeasStatus st = write_row(ctx, id, (int64_t)nargs + t_mode * 10);
    printf("  body write %" PRId64 " -> %d\n", id, st);
    if (st != GEAS_OK) return st;
    if (t_mode == T_TYPE) return GEAS_ERR_TYPE;
    if (t_mode == T_BREAK) printf("  body break -> %d\n", geas_contract_break(ctx));
    memset(out, 0, sizeof(*out));
    out->ty = GEAS_TY_RESULT;
    out->tag = t_mode == T_ERR ? 1 : 0;
    if (out->tag == 0) return GEAS_OK;
    GeasValue* box = geas_box(ctx);
    if (box) *box = t_int(id);
    out->as.box = box;
    return GEAS_OK;
}

/* ---- descriptors ---- */

static void txn_shape(uint32_t k) {
    TxnShape* s = &t_shapes[k];
    memset(s, 0, sizeof(*s));
    snprintf(s->name, sizeof(s->name), "Txn%u", k);
    s->subs[0] = "Episode";
    s->subs[1] = "Plain";
    s->flags[0] = GEAS_SUB_TRANSACTIONAL;
    s->flags[1] = t_chance(30) ? GEAS_SUB_TRANSACTIONAL : 0;
    uint32_t npledges = 2 + t_below(TXN_PLEDGES - 1);
    for (uint32_t i = 0; i < npledges; i++) {
        snprintf(s->pnames[i], sizeof(s->pnames[i]), "t%u", i);
        snprintf(s->qualified[i], sizeof(s->qualified[i]), "Txn%u.t%u", k, i);
        int32_t sub = i < 2 ? 0 : (int32_t)t_below(3) - 1;
        s->pledges[i] = (GeasPledgeDesc){ s->pnames[i], NULL, 0, txn_body, sub };
    }
    s->vow = (GeasVowDesc){ .name = "dsn", .ty = GEAS_TY_STRING };
    s->desc.name = s->name;
    s->desc.shape_hash = 0x7000 + k;
    s->desc.version = 1;
    s->desc.npledges = npledges;
    s->desc.pledges = s->pledges;
    s->desc.nvows = 1;
    s->desc.vows = &s->vow;
    s->desc.nsubs = 2;
    s->desc.subs = s->subs;
    s->desc.nschemas = 1;
    s->desc.schemas = &t_schema;
    s->desc.sub_flags = s->flags;
    printf("txn register %s pledges %u plain %u:", s->name, npledges, s->flags[1]);
    for (uint32_t i = 0; i < npledges; i++) printf(" %d", s->pledges[i].sub);
    printf(" -> %d\n", geas_register_contract(dc_runtime(), &s->desc));
}

void dct_register(const char* dir, uint64_t seed) {
    t_dir = dir;
    t_state ^= seed;
    for (uint32_t k = 0; k < TXN_SHAPES; k++) txn_shape(k);
}

/* ---- reading the file ---- */

static uint8_t t_arena[1 << 16];
static size_t t_used;

static uint8_t* arena_bytes(void* ctx, uint64_t n) {
    (void)ctx;
    size_t need = ((size_t)n + 15) & ~(size_t)15;
    if (t_used + need > sizeof(t_arena)) return NULL;
    uint8_t* p = t_arena + t_used;
    t_used += need;
    return p;
}

static void print_rows(const GeasValue* rows) {
    for (size_t i = 0; i < rows->as.list.len; i++) {
        const GeasValue* rec = &((const GeasValue*)rows->as.list.data)[i];
        const GeasValue* f = rec->as.list.data;
        printf(" %" PRId64 ":%" PRId64, f[0].as.i, f[1].as.i);
    }
}

/* The rows the file holds now, through a connection of its own */
static void dump_durable(const char* path) {
    GeasStore* st = NULL;
    GeasStatus open = geas_store_open(path, &st);
    printf("durable %d", open);
    if (open == GEAS_OK) {
        static const uint32_t types[TXN_COLS] = { GEAS_TY_INT, GEAS_TY_INT };
        GeasStoreAlloc alloc = { arena_bytes, NULL };
        GeasValue rows;
        t_used = 0;
        GeasStatus q = geas_store_query(st, "SELECT id, tag FROM rows ORDER BY id", NULL, 0,
                                        types, NULL, TXN_COLS, &alloc, &rows);
        printf(" query %d", q);
        if (q == GEAS_OK) print_rows(&rows);
    }
    printf("\n");
    geas_store_close(st);
}

/* The rows the instance itself sees, its open episode included */
static void print_seen(GeasContract* c) {
    GeasValue floor = t_int(0);
    GeasStoreTerm term = { 0, GEAS_CMP_GE, &floor };
    GeasValue out;
    GeasStatus st = geas_store_count_where(c, &t_schema, &term, 1, &out);
    printf(" seen %d", st);
    const GeasValue* count = out.as.box;
    if (st == GEAS_OK && out.ty == GEAS_TY_RESULT && count) printf(" %" PRId64, count->as.i);
    printf("\n");
}

/* ---- the walk ---- */

static void txn_fulfill(GeasContract* c, const TxnShape* s) {
    uint32_t p = t_chance(8) ? s->desc.npledges : t_below(s->desc.npledges);
    char name[8];
    snprintf(name, sizeof(name), "t%u", p);
    t_mode = (int)(t_chance(55) ? T_OK : t_below(T_COUNT));
    GeasValue out;
    memset(&out, 0, sizeof(out));
    printf("txn fulfill %s mode %d\n", name, t_mode);
    GeasStatus st;
    if (t_chance(50)) {
        st = geas_pledge_fulfill_sync(c, name, NULL, 0, NULL, 0, &out);
    } else {
        GeasFuture* f = geas_pledge_fulfill(c, name, NULL, 0, NULL, 0);
        st = geas_future_wait(f, &out);
        geas_future_release(f);
    }
    int tag = st == GEAS_OK ? (int)out.tag : -1;
    printf(" -> %d tag %d", st, tag);
    printf(" state %d", geas_contract_state(c));
    print_seen(c);
}

/* A dsn for case i: a fresh file mostly, now and then one a sign refuses */
static int txn_dsn(uint32_t i, char* path, size_t cap, GeasVowBinding* bind) {
    snprintf(path, cap, "%s/txn_%u.db", t_dir, i);
    uint32_t pick = t_below(100);
    if (pick < 4) return 0;
    bind->name = "dsn";
    bind->value.ty = GEAS_TY_STRING;
    bind->value.as.s.ptr = (uint8_t*)path;
    bind->value.as.s.len = (uint32_t)strlen(path);
    if (pick < 8) bind->value = t_int(5);
    if (pick < 12 && pick >= 8) bind->value.as.s.len = 0;
    if (pick < 18 && pick >= 12) {
        GeasStore* st = NULL;
        if (geas_store_open(path, &st) == GEAS_OK) {
            printf("txn foreign table %d\n", geas_store_exec(st, "CREATE TABLE rows(x TEXT)"));
            geas_store_close(st);
        }
    }
    return 1;
}

static void txn_walk(GeasContract* c, const TxnShape* s) {
    uint32_t nops = 2 + t_below(9);
    for (uint32_t k = 0; k < nops; k++) {
        uint32_t op = t_below(100);
        if (op < 82) txn_fulfill(c, s);
        else if (op < 88) {
            GeasStatus b = geas_contract_break(c);
            printf("txn break %d state %d", b, geas_contract_state(c));
            print_seen(c);
        } else if (op < 96) {
            printf("txn partial %zu/%zu/%zu\n", geas_partial_count(c, GEAS_ITEM_FULFILLED),
                   geas_partial_count(c, GEAS_ITEM_PENDING), geas_partial_count(c, GEAS_ITEM_BROKEN));
        } else {
            printf("txn cancel %d\n", geas_contract_request_cancel(c));
        }
    }
}

static void txn_case(uint32_t i) {
    const TxnShape* s = &t_shapes[t_below(TXN_SHAPES)];
    char path[1024];
    GeasVowBinding bind;
    memset(&bind, 0, sizeof(bind));
    size_t n = (size_t)txn_dsn(i, path, sizeof(path), &bind);
    GeasContract* c = NULL;
    GeasStatus st = geas_contract_sign(dc_runtime(), s->name, &bind, n, 0, &c);
    printf("txn case %u sign %s vows %zu -> %d\n", i, s->name, n, st);
    if (st == GEAS_OK) {
        txn_walk(c, s);
        GeasStatus b = geas_contract_break(c);
        printf("txn end break %d free %d\n", b, geas_contract_free(c));
    }
    dump_durable(path);
}

void dct_run(uint32_t cases) {
    if (!t_dir) return;
    for (uint32_t i = 0; i < cases; i++) txn_case(i);
}
