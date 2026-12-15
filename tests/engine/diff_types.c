/* The random type tables of the engine differential: a contract per case
 * with one vow of a random type, signed with a value built to that type or
 * built to miss it, and a contract per case with a course slot table the
 * registrar holds to the smallest value rules */
#include "diff.h"

#include <stdlib.h>
#include <string.h>

/* The scalar nodes every table ends with, so a map always has a key to name */
static const uint32_t TAIL[] = { GEAS_TY_UNIT, GEAS_TY_INT, GEAS_TY_UINT, GEAS_TY_FLOAT,
                                 GEAS_TY_BOOL, GEAS_TY_BYTE, GEAS_TY_CHAR, GEAS_TY_STRING,
                                 GEAS_TY_BYTES };
static const uint32_t TAIL_KEYABLE[] = { 1, 2, 4, 5, 6, 7 };
static const uint32_t SHAPES[] = { GEAS_TY_LIST, GEAS_TY_MAP, GEAS_TY_TUPLE, GEAS_TY_OPTION,
                                   GEAS_TY_RESULT, GEAS_TY_RECORD, GEAS_TY_SUM };

#define COUNT(xs) (sizeof(xs) / sizeof((xs)[0]))
#define NTAIL ((uint32_t)COUNT(TAIL))

typedef struct Table {
    GeasTypeNode* nodes;
    uint32_t n;
} Table;

static uint32_t* kids_of(uint32_t n) {
    return diff_keep(n * sizeof(uint32_t));
}

/* A kid below node i, mostly further down the table and now and then
 * anywhere, the back edge a recursive type is */
static uint32_t pick_kid(const Table* t, uint32_t i) {
    if (diff_chance(10)) return diff_below(t->n);
    return i + 1 + diff_below(t->n - i - 1);
}

static void build_sum(Table* t, uint32_t i) {
    GeasTypeNode* node = &t->nodes[i];
    node->nvariants = 1 + diff_below(3);
    GeasTypeVariant* vs = diff_keep(node->nvariants * sizeof(GeasTypeVariant));
    for (uint32_t v = 0; v < node->nvariants; v++) {
        vs[v].name = "V";
        vs[v].nfields = diff_below(3);
        uint32_t* fields = kids_of(vs[v].nfields);
        for (uint32_t f = 0; f < vs[v].nfields; f++) fields[f] = pick_kid(t, i);
        vs[v].fields = fields;
    }
    node->variants = vs;
}

static void build_node(Table* t, uint32_t i) {
    GeasTypeNode* node = &t->nodes[i];
    node->tag = SHAPES[diff_below(COUNT(SHAPES))];
    if (node->tag == GEAS_TY_SUM) return build_sum(t, i);
    uint32_t n = node->tag == GEAS_TY_LIST || node->tag == GEAS_TY_OPTION ? 1
               : node->tag == GEAS_TY_MAP || node->tag == GEAS_TY_RESULT ? 2 : diff_below(4);
    uint32_t* kids = kids_of(n);
    for (uint32_t k = 0; k < n; k++) kids[k] = pick_kid(t, i);
    if (node->tag == GEAS_TY_MAP && !diff_chance(5)) {
        kids[0] = t->n - NTAIL + TAIL_KEYABLE[diff_below(COUNT(TAIL_KEYABLE))];
    }
    node->nkids = n;
    node->kids = kids;
}

/* A table the registrar should take, now and then with one fault it must
 * refuse */
static Table build_table(void) {
    Table t;
    uint32_t shapes = 1 + diff_below(6);
    t.n = shapes + NTAIL;
    t.nodes = diff_keep(t.n * sizeof(GeasTypeNode));
    for (uint32_t i = 0; i < NTAIL; i++) t.nodes[shapes + i].tag = TAIL[i];
    for (uint32_t i = 0; i < shapes; i++) build_node(&t, i);
    if (!diff_chance(4)) return t;
    GeasTypeNode* hit = &t.nodes[diff_below(shapes)];
    if (hit->nkids) ((uint32_t*)hit->kids)[0] = t.n + 3;
    else hit->tag = GEAS_TY_PLEDGE_REF;
    return t;
}

/* ---- values built to a type ---- */

/* The values one top level build may still make, so a recursive type with a
 * wide fan out stays small */
static uint32_t g_budget;


static GeasValue typed(const Table* t, uint32_t ty, uint32_t depth);

static GeasValue typed_slots(const Table* t, const uint32_t* kids, uint32_t n, uint32_t depth) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    if (geas_tuple_new(diff_arena(), n, &v) != GEAS_OK) return v;
    GeasValue* slots = (GeasValue*)v.as.list.data;
    for (uint32_t i = 0; i < n; i++) slots[i] = typed(t, kids[i], depth + 1);
    return v;
}

static GeasValue typed_list(const Table* t, const GeasTypeNode* node, uint32_t depth) {
    GeasValue v;
    uint32_t elem = node->kids[0] < t->n ? t->nodes[node->kids[0]].tag : GEAS_TY_UNIT;
    geas_list_new(diff_arena(), elem, 0, &v);
    uint32_t n = diff_below(4);
    for (uint32_t i = 0; i < n; i++) {
        GeasValue e = typed(t, node->kids[0], depth + 1);
        if (e.ty == elem) geas_list_push(diff_arena(), &v, &e);
    }
    return v;
}

static GeasValue typed_map(const Table* t, const GeasTypeNode* node, uint32_t depth) {
    uint32_t key = node->kids[0] < t->n ? t->nodes[node->kids[0]].tag : GEAS_TY_INT;
    GeasValue m = geas_map_new(diff_arena(), key);
    uint32_t n = diff_below(4);
    for (uint32_t i = 0; i < n; i++) {
        GeasValue k = typed(t, node->kids[0], depth + 1);
        GeasValue v = typed(t, node->kids[1], depth + 1);
        if (k.ty == key) geas_map_set(diff_arena(), &m, &k, &v);
    }
    return m;
}

static GeasValue typed_boxed(const Table* t, const GeasTypeNode* node, uint32_t depth) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = node->tag;
    v.tag = node->tag == GEAS_TY_OPTION && diff_chance(30) ? 0 : diff_below(2);
    if (node->tag == GEAS_TY_OPTION && v.tag == 0) return v;
    uint32_t inner = node->kids[node->tag == GEAS_TY_OPTION ? 0 : v.tag];
    if (inner < t->n && t->nodes[inner].tag == GEAS_TY_UNIT && diff_chance(50)) return v;
    GeasValue* box = geas_box(diff_arena());
    *box = typed(t, inner, depth + 1);
    v.as.box = box;
    return v;
}

/* A value of type ty, past depth 24 or the budget a Unit most types refuse */
static GeasValue typed(const Table* t, uint32_t ty, uint32_t depth) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    if (ty >= t->n || depth > 24 || g_budget == 0) return v;
    g_budget--;
    const GeasTypeNode* node = &t->nodes[ty];
    switch (node->tag) {
    case GEAS_TY_LIST: v = typed_list(t, node, depth); break;
    case GEAS_TY_MAP: v = typed_map(t, node, depth); break;
    case GEAS_TY_TUPLE:
    case GEAS_TY_RECORD:
        v = typed_slots(t, node->kids, node->nkids, depth);
        v.ty = node->tag;
        break;
    case GEAS_TY_SUM: {
        uint32_t tag = diff_below(node->nvariants);
        v = typed_slots(t, node->variants[tag].fields, node->variants[tag].nfields, depth);
        v.ty = GEAS_TY_SUM;
        v.tag = tag;
        break;
    }
    case GEAS_TY_OPTION:
    case GEAS_TY_RESULT: v = typed_boxed(t, node, depth); break;
    default: v = diff_scalar(node->tag); break;
    }
    if (diff_chance(2)) diff_mutate(&v);
    return v;
}

static GeasValue typed_top(const Table* t, uint32_t ty) {
    g_budget = 400;
    return typed(t, ty, 0);
}

/* ---- the contracts ---- */

static GeasStatus dummy_body(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out) {
    (void)ctx;
    (void)args;
    (void)nargs;
    memset(out, 0, sizeof(*out));
    return GEAS_OK;
}

static uint32_t dummy_course(void* ctx, GeasCourseFrame* frame) {
    (void)ctx;
    (void)frame;
    return 0;
}

static char* name_of(const char* stem, uint32_t i) {
    char* s = diff_keep(32);
    snprintf(s, 32, "%s%u", stem, i);
    return s;
}

/* Zero to two pledges, each with a body and a mangled name of its own */
static void add_pledges(GeasContractDesc* d, const Table* t, uint32_t i) {
    d->npledges = diff_below(3);
    GeasPledgeDesc* ps = diff_keep((d->npledges + 1) * sizeof(GeasPledgeDesc));
    GeasItemTypes* its = diff_keep((d->npledges + 1) * sizeof(GeasItemTypes));
    for (uint32_t p = 0; p < d->npledges; p++) {
        char* mangled = diff_keep(64);
        snprintf(mangled, 64, "__geas_ash_6Conf%02u_1p_%016llx_v1", i % 100,
                 (unsigned long long)(diff_next() ^ p));
        ps[p].name = p ? "second" : "first";
        ps[p].mangled = mangled;
        ps[p].fn = dummy_body;
        ps[p].sub = -1;
        its[p].ret = diff_below(t->n);
    }
    d->pledges = ps;
    d->item_types = its;
}

static void add_attrs(GeasContractDesc* d) {
    d->nattrs = diff_below(3);
    GeasAttrDesc* as = diff_keep((d->nattrs + 1) * sizeof(GeasAttrDesc));
    for (uint32_t a = 0; a < d->nattrs; a++) {
        as[a].name = a ? "queue" : "region";
        as[a].owner = GEAS_ATTR_CONTRACT;
        as[a].value = diff_scalar(diff_chance(50) ? GEAS_TY_INT : GEAS_TY_BOOL);
        if (diff_chance(10)) as[a].value.as.b = 2;
    }
    d->attrs = as;
}

static void report_attrs(GeasRuntime* rt, const char* name) {
    size_t n = 0;
    const GeasValue* v = NULL;
    GeasStatus st = geas_attr_count(rt, name, &n);
    printf("attrs %d %zu", st, n);
    st = geas_contract_attr(rt, name, "region", &v);
    printf(" region %d %d\n", st, v != NULL);
    if (v) diff_print_render("  attr", v);
}

static void sign_case(GeasRuntime* rt, const GeasContractDesc* d, const Table* t) {
    GeasVowBinding vow = { "v", typed_top(t, d->vow_types[0]) };
    if (diff_chance(5)) vow.value = diff_value(3);
    size_t nvows = diff_chance(80) ? 1 : 0;
    GeasContract* c = NULL;
    GeasStatus st = geas_contract_sign(rt, d->name, &vow, nvows, 0, &c);
    printf("sign %zu %d\n", nvows, st);
    if (st != GEAS_OK) return;
    const GeasValue* got = geas_vow_ref(c, "v");
    printf("vow %d eq %d state %s\n", got != NULL, nvows && got ? geas_value_eq(got, &vow.value) : -1,
           geas_state_name(geas_contract_state(c)));
    if (got) diff_print_render("  vow", got);
    GeasStatus b = geas_contract_break(c);
    GeasStatus again = geas_contract_break(c);
    int is_vow_left = geas_vow_ref(c, "v") != NULL;
    printf("break %d %d vow %d free %d\n", b, again, is_vow_left, geas_contract_free(c));
}

void diff_types_run(GeasRuntime* rt, uint32_t cases) {
    for (uint32_t i = 0; i < cases; i++) {
        Table t = build_table();
        GeasContractDesc* d = diff_keep(sizeof(GeasContractDesc));
        GeasVowDesc* vow = diff_keep(sizeof(GeasVowDesc));
        uint32_t* vow_types = kids_of(1);
        d->name = name_of("Conf", i);
        d->shape_hash = diff_next();
        d->version = 1 + diff_below(3);
        vow_types[0] = diff_chance(5) ? GEAS_NO_TYPE : diff_below(t.n);
        vow->name = "v";
        vow->ty = vow_types[0] < t.n ? t.nodes[vow_types[0]].tag : GEAS_TY_INT;
        if (diff_chance(3)) vow->ty = GEAS_TY_STRING;
        vow->has_default = diff_chance(30);
        if (vow->has_default) vow->default_value = typed_top(&t, vow_types[0]);
        d->nvows = 1;
        d->vows = vow;
        d->ntypes = t.n;
        d->types = t.nodes;
        d->vow_types = vow_types;
        add_pledges(d, &t, i);
        add_attrs(d);
        GeasStatus st = geas_register_contract_sized(rt, d, sizeof(*d));
        printf("conform %u register %d\n", i, st);
        if (st != GEAS_OK) continue;
        report_attrs(rt, d->name);
        sign_case(rt, d, &t);
    }
}

/* A chain of n tuples over an Int, or of records holding the next one
 * twice, the depth and the node count the slot rules bound */
static Table chain_table(uint32_t n, int is_doubling) {
    Table t;
    t.n = n + 1;
    t.nodes = diff_keep(t.n * sizeof(GeasTypeNode));
    for (uint32_t i = 0; i < n; i++) {
        uint32_t* kids = kids_of(2);
        kids[0] = kids[1] = i + 1;
        t.nodes[i].tag = is_doubling ? GEAS_TY_RECORD : GEAS_TY_TUPLE;
        t.nodes[i].nkids = is_doubling ? 2 : 1;
        t.nodes[i].kids = kids;
    }
    t.nodes[n].tag = GEAS_TY_INT;
    return t;
}

static Table slot_table(void) {
    static const uint32_t DEPTHS[] = { 254, 255, 256, 257 };
    static const uint32_t DOUBLINGS[] = { 11, 12, 13 };
    uint32_t pick = diff_below(10);
    if (pick == 0) return chain_table(DEPTHS[diff_below(COUNT(DEPTHS))], 0);
    if (pick == 1) return chain_table(DOUBLINGS[diff_below(COUNT(DOUBLINGS))], 1);
    return build_table();
}

void diff_slots_run(GeasRuntime* rt, uint32_t cases) {
    for (uint32_t i = 0; i < cases; i++) {
        Table t = slot_table();
        GeasContractDesc* d = diff_keep(sizeof(GeasContractDesc));
        d->name = name_of("Slots", i);
        d->shape_hash = diff_next();
        d->version = 1;
        d->ntypes = t.n;
        d->types = t.nodes;
        d->course_fn = diff_chance(95) ? dummy_course : NULL;
        d->course_nslots = diff_chance(95) ? 1 + diff_below(3) : 0;
        uint32_t* slots = kids_of(d->course_nslots + 1);
        for (uint32_t s = 0; s < d->course_nslots; s++) {
            slots[s] = diff_chance(10) ? GEAS_NO_TYPE : diff_below(t.n);
        }
        if (d->course_nslots && diff_chance(50)) slots[0] = 0;
        d->course_slot_types = slots;
        printf("slots %u register %d\n", i, geas_register_contract_sized(rt, d, sizeof(*d)));
    }
}
