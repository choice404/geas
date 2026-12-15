/* diff_values: random value trees through the value surface, the wire codec,
 * the deep copy, equality, and the renderer, printed as text. Run against
 * the C engine and the C++ engine, the two outputs must be identical.
 *
 *   diff_values [cases] [seed] */
#include "diff.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

static uint64_t g_state = 0x9E3779B97F4A7C15ull;
static GeasRuntime* g_rt;
static GeasContract* g_arena;
static void** g_kept;
static size_t g_nkept;

uint64_t diff_next(void) {
    g_state ^= g_state >> 12;
    g_state ^= g_state << 25;
    g_state ^= g_state >> 27;
    return g_state * 0x2545F4914F6CDD1Dull;
}

uint32_t diff_below(uint32_t n) {
    return n ? (uint32_t)(diff_next() % n) : 0;
}

int diff_chance(uint32_t percent) {
    return diff_below(100) < percent;
}

void* diff_keep(size_t n) {
    void* p = calloc(1, n ? n : 1);
    void** grown = realloc(g_kept, (g_nkept + 1) * sizeof(void*));
    if (!p || !grown) {
        fprintf(stderr, "diff_values: out of memory\n");
        exit(2);
    }
    g_kept = grown;
    g_kept[g_nkept++] = p;
    return p;
}

void diff_release_all(void) {
    for (size_t i = 0; i < g_nkept; i++) free(g_kept[i]);
    free(g_kept);
    g_kept = NULL;
    g_nkept = 0;
}

GeasContract* diff_arena(void) {
    return g_arena;
}

/* A fresh arena instance, the old one broken and freed with its heap */
static void arena_cycle(void) {
    if (g_arena) {
        GeasStatus b = geas_contract_break(g_arena);
        GeasStatus f = geas_contract_free(g_arena);
        printf("arena break %d free %d\n", b, f);
    }
    GeasStatus st = geas_contract_sign(g_rt, "Arena", NULL, 0, 0, &g_arena);
    if (st != GEAS_OK) {
        fprintf(stderr, "diff_values: arena sign %d\n", st);
        exit(2);
    }
}

/* ---- generation ---- */

static const uint32_t SCALARS[] = { GEAS_TY_UNIT, GEAS_TY_INT, GEAS_TY_UINT, GEAS_TY_FLOAT,
                                    GEAS_TY_BOOL, GEAS_TY_BYTE, GEAS_TY_CHAR, GEAS_TY_STRING,
                                    GEAS_TY_BYTES };
static const uint32_t KEYABLE[] = { GEAS_TY_INT, GEAS_TY_UINT, GEAS_TY_BOOL, GEAS_TY_BYTE,
                                    GEAS_TY_CHAR, GEAS_TY_STRING };
static const uint32_t COMPOSITES[] = { GEAS_TY_LIST, GEAS_TY_MAP, GEAS_TY_TUPLE, GEAS_TY_OPTION,
                                       GEAS_TY_RESULT, GEAS_TY_RECORD, GEAS_TY_SUM };
static const int64_t INTS[] = { 0, 1, -1, INT64_MIN, INT64_MAX, 42, -1000000007 };
static const double FLOATS[] = { 0.0, -0.0, 1.5, -2.25, 1e300, -1e-310, 1.0 / 0.0, 3.14159 };
static const char* PIECES[] = { "a", "Z", "q", " ", "\"", "\\", "\x01", "\x7f", "\xc3\xa9",
                                "\xe2\x82\xac", "\xf0\x9f\x98\x80", "0" };
static const char* BAD_PIECES[] = { "\xff", "\xc0\x80", "\xed\xa0\x80", "\xe2\x82", "\xf4\x90\x80\x80" };

#define COUNT(xs) (sizeof(xs) / sizeof((xs)[0]))

static GeasValue zero_of(uint32_t ty) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = ty;
    return v;
}

static GeasValue gen_text(uint32_t ty) {
    uint8_t buf[96];
    size_t len = 0;
    uint32_t n = diff_below(ty == GEAS_TY_BYTES ? 40 : 10);
    for (uint32_t i = 0; i < n && len < 80; i++) {
        if (ty == GEAS_TY_BYTES) {
            buf[len++] = (uint8_t)diff_next();
            continue;
        }
        const char* p = diff_chance(3) ? BAD_PIECES[diff_below(COUNT(BAD_PIECES))]
                                       : PIECES[diff_below(COUNT(PIECES))];
        size_t pl = strlen(p);
        memcpy(buf + len, p, pl);
        len += pl;
    }
    if (ty == GEAS_TY_BYTES) return geas_bytes_copy(g_arena, buf, len);
    return geas_string_copy(g_arena, buf, len);
}

GeasValue diff_scalar(uint32_t ty) {
    GeasValue v = zero_of(ty);
    switch (ty) {
    case GEAS_TY_INT: v.as.i = diff_chance(50) ? INTS[diff_below(COUNT(INTS))] : (int64_t)diff_next(); break;
    case GEAS_TY_UINT: v.as.u = diff_chance(30) ? UINT64_MAX : diff_next(); break;
    case GEAS_TY_FLOAT: v.as.f = FLOATS[diff_below(COUNT(FLOATS))]; break;
    case GEAS_TY_BOOL: v.as.b = (uint8_t)diff_below(2); break;
    case GEAS_TY_BYTE: v.as.b = (uint8_t)diff_next(); break;
    case GEAS_TY_CHAR: v.as.ch = diff_chance(80) ? diff_below(0x800) : diff_below(0x10FFFF); break;
    case GEAS_TY_STRING:
    case GEAS_TY_BYTES: return gen_text(ty);
    default: break;
    }
    return v;
}

static uint32_t pick_tag(uint32_t depth) {
    if (depth == 0 || diff_chance(45)) return SCALARS[diff_below(COUNT(SCALARS))];
    return COMPOSITES[diff_below(COUNT(COMPOSITES))];
}

static GeasValue gen_of(uint32_t ty, uint32_t depth);

static GeasValue gen_slots(uint32_t ty, uint32_t depth) {
    GeasValue v;
    if (geas_tuple_new(g_arena, diff_below(4), &v) != GEAS_OK) return zero_of(GEAS_TY_UNIT);
    GeasValue* slots = (GeasValue*)v.as.list.data;
    for (uint64_t i = 0; i < v.as.list.len; i++) slots[i] = diff_value(depth - 1);
    v.ty = ty;
    if (ty == GEAS_TY_SUM) v.tag = diff_below(4);
    return v;
}

static GeasValue gen_list(uint32_t depth) {
    uint32_t elem = pick_tag(depth - 1);
    GeasValue v;
    if (geas_list_new(g_arena, elem, diff_below(3), &v) != GEAS_OK) return zero_of(GEAS_TY_UNIT);
    uint32_t n = diff_below(5);
    for (uint32_t i = 0; i < n; i++) {
        GeasValue e = gen_of(elem, depth - 1);
        GeasStatus st = geas_list_push(g_arena, &v, &e);
        if (st != GEAS_OK) printf("gen push %d\n", st);
    }
    return v;
}

static GeasValue gen_map(uint32_t depth) {
    uint32_t key = KEYABLE[diff_below(COUNT(KEYABLE))];
    GeasValue m = geas_map_new(g_arena, key);
    uint32_t n = diff_below(5);
    for (uint32_t i = 0; i < n; i++) {
        GeasValue k = diff_scalar(key);
        GeasValue val = diff_value(depth - 1);
        GeasStatus st = geas_map_set(g_arena, &m, &k, &val);
        if (st != GEAS_OK) printf("gen map set %d\n", st);
    }
    return m;
}

static GeasValue gen_boxed(uint32_t ty, uint32_t depth) {
    GeasValue v = zero_of(ty);
    v.tag = diff_below(2);
    if (ty == GEAS_TY_OPTION && v.tag == 0) return v;
    if (ty == GEAS_TY_RESULT && diff_chance(15)) return v;
    GeasValue* box = geas_box(g_arena);
    if (!box) return v;
    *box = diff_value(depth - 1);
    v.as.box = box;
    return v;
}

static GeasValue gen_of(uint32_t ty, uint32_t depth) {
    if (depth == 0) return diff_scalar(ty == GEAS_TY_LIST ? GEAS_TY_UNIT : ty);
    switch (ty) {
    case GEAS_TY_LIST: return gen_list(depth);
    case GEAS_TY_MAP: return gen_map(depth);
    case GEAS_TY_TUPLE:
    case GEAS_TY_RECORD:
    case GEAS_TY_SUM: return gen_slots(ty, depth);
    case GEAS_TY_OPTION:
    case GEAS_TY_RESULT: return gen_boxed(ty, depth);
    default: return diff_scalar(ty);
    }
}

/* A small fault in a value the generator built, each one a value a host
 * could hand the runtime and the renderer can still read safely */
void diff_mutate(GeasValue* v) {
    switch (diff_below(7)) {
    case 0: v->tag = 1 + diff_below(3); break;
    case 1: v->ty = diff_chance(50) ? GEAS_TY_PLEDGE_REF : 77; break;
    case 2:
        if (v->ty == GEAS_TY_BOOL) v->as.b = 2;
        if (v->ty == GEAS_TY_CHAR) v->as.ch = diff_chance(50) ? 0xD800 : 0x110000;
        break;
    case 3:
        if ((v->ty == GEAS_TY_LIST || v->ty == GEAS_TY_MAP) && v->as.list.len) v->as.list.cap = v->as.list.len - 1;
        break;
    case 4:
        if (v->ty == GEAS_TY_MAP && v->as.list.len >= 4) {
            GeasValue* e = (GeasValue*)v->as.list.data;
            e[2] = e[0];
        }
        break;
    case 5:
        if (v->ty == GEAS_TY_LIST) v->as.list.elem_ty = SCALARS[diff_below(COUNT(SCALARS))];
        break;
    default:
        if (v->ty == GEAS_TY_OPTION && v->tag == 0) v->as.box = geas_box(g_arena);
        break;
    }
}

GeasValue diff_value(uint32_t depth) {
    GeasValue v = gen_of(pick_tag(depth), depth);
    if (diff_chance(2)) diff_mutate(&v);
    return v;
}

/* Some around Some, n levels, the nesting the depth limits count */
static GeasValue gen_chain(uint32_t n) {
    GeasValue v = diff_scalar(GEAS_TY_INT);
    for (uint32_t i = 0; i < n; i++) {
        GeasValue* box = geas_box(g_arena);
        *box = v;
        v = zero_of(GEAS_TY_OPTION);
        v.tag = 1;
        v.as.box = box;
    }
    return v;
}

/* ---- the operations ---- */

static uint64_t fnv(const uint8_t* p, size_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

void diff_print_render(const char* label, const GeasValue* v) {
    size_t need = 0;
    GeasStatus st = geas_value_render(v, NULL, 0, &need);
    char* buf = malloc(need ? need : 1);
    GeasStatus wr = geas_value_render(v, buf, need, &need);
    printf("%s %d %d %zu %s\n", label, st, wr, need, wr == GEAS_OK ? buf : "");
    free(buf);
}

static void decode_probe(const char* label, const uint8_t* buf, size_t len, const GeasValue* want) {
    GeasValue out;
    size_t used = 99;
    GeasStatus st = geas_wire_decode_value(g_arena, buf, len, &out, &used);
    printf("%s %d used %zu", label, st, used);
    if (want) printf(" eq %d", geas_value_eq(want, &out));
    printf("\n");
    if (st == GEAS_OK) diff_print_render("  decoded", &out);
}

static void wire_probe(const GeasValue* v) {
    size_t need = 7;
    GeasStatus st = geas_wire_encode_value(v, NULL, 0, &need);
    printf("encode size %d need %zu\n", st, need);
    if (st != GEAS_ERR_OOM || need == 0) return;
    uint8_t* buf = malloc(need);
    st = geas_wire_encode_value(v, buf, need, &need);
    printf("encode %d fnv %016" PRIx64 "\n", st, fnv(buf, need));
    decode_probe("decode", buf, need, v);
    decode_probe("decode half", buf, need / 2, NULL);
    if (need > 8) {
        size_t at = 8 + diff_below((uint32_t)need - 8);
        buf[at] ^= (uint8_t)(1u << diff_below(8));
        decode_probe("decode flipped", buf, need, NULL);
    }
    free(buf);
}

static void copy_probe(const GeasValue* v) {
    GeasValue cp;
    GeasStatus st = geas_value_deep_copy(g_arena, v, &cp);
    printf("copy %d", st);
    if (st == GEAS_OK) printf(" eq %d", geas_value_eq(v, &cp));
    printf("\n");
}

static void surface_probe(GeasValue* v) {
    GeasValue out = zero_of(GEAS_TY_UNIT);
    const GeasValue* got = NULL;
    if (v->ty == GEAS_TY_LIST || v->ty == GEAS_TY_TUPLE) printf("get %d\n", geas_list_get(v, 0) != NULL);
    if (v->ty == GEAS_TY_LIST && v->as.list.len) {
        GeasValue first = *geas_list_get(v, 0);
        GeasStatus set = geas_list_set(v, 0, &first);
        printf("set %d push %d\n", set, geas_list_push(g_arena, v, &first));
    }
    if (v->ty == GEAS_TY_MAP && v->as.list.len >= 2) {
        int hit = geas_map_get(v, (const GeasValue*)v->as.list.data, &got);
        printf("map get %d\n", hit);
    }
    if (v->ty == GEAS_TY_STRING) {
        printf("string eq %d concat %d\n", geas_string_eq(v, v), geas_string_concat(g_arena, v, v, &out));
        out = zero_of(GEAS_TY_UNIT);
        printf("bytes from %d\n", geas_bytes_from(g_arena, v, &out));
        if (out.ty == GEAS_TY_BYTES) diff_print_render("  bytes", &out);
    }
    if (v->ty == GEAS_TY_BYTES) {
        out = zero_of(GEAS_TY_UNIT);
        printf("bytes text %d\n", geas_bytes_text(g_arena, v, &out));
        diff_print_render("  text", &out);
        printf("bytes list %d\n", geas_bytes_list(g_arena, v, &out));
        printf("bytes concat %d\n", geas_bytes_concat(g_arena, v, v, &out));
    }
}

static void run_case(uint32_t i) {
    GeasValue v = diff_chance(2) ? gen_chain(250 + diff_below(60)) : diff_value(1 + diff_below(5));
    printf("case %u ty %u tag %u\n", i, v.ty, v.tag);
    diff_print_render("render", &v);
    printf("eq self %d\n", geas_value_eq(&v, &v));
    wire_probe(&v);
    copy_probe(&v);
    surface_probe(&v);
}

/* The pointer checks every shim makes, in the order the C runtime makes them */
static void null_probes(void) {
    GeasValue v = zero_of(GEAS_TY_UNIT);
    size_t need = 0;
    printf("null render %d %d\n", geas_value_render(NULL, NULL, 0, &need), geas_value_render(&v, NULL, 0, NULL));
    printf("null encode %d decode %d %d\n", geas_wire_encode_value(NULL, NULL, 0, &need),
           geas_wire_decode_value(NULL, NULL, 0, &v, NULL), geas_wire_decode_value(g_arena, NULL, 4, &v, NULL));
    printf("null list %d %d %d\n", geas_list_new(NULL, 0, 0, &v), geas_list_push(g_arena, NULL, &v),
           geas_list_set(&v, 0, &v));
    printf("null map %d %d tuple %d copy %d\n", geas_map_set(NULL, &v, &v, &v),
           geas_map_new_into(g_arena, 0, NULL), geas_tuple_new(g_arena, 0, NULL),
           geas_value_deep_copy(g_arena, NULL, &v));
    printf("null string %d %d bytes %d %d %d\n", geas_string_copy_into(g_arena, NULL, 3, &v),
           geas_string_concat(g_arena, &v, &v, &v), geas_bytes_copy_into(NULL, NULL, 0, &v),
           geas_bytes_text(g_arena, &v, &v), geas_bytes_from(g_arena, &v, &v));
    printf("null box %d bytes %d eq %d %d\n", geas_box(NULL) == NULL, geas_bytes(NULL, 1) == NULL,
           geas_value_eq(NULL, NULL), geas_string_eq(&v, NULL));
    uint8_t hdr[GEAS_WIRE_HEADER_LEN];
    GeasWireFrame fr;
    memset(&fr, 0, sizeof(fr));
    GeasStatus bad = geas_wire_frame_write(0, 1, 2, hdr);
    GeasStatus good = geas_wire_frame_write(1, 7, 9, hdr);
    GeasStatus read = geas_wire_frame_read(hdr, &fr);
    printf("frame %d %d %d kind %u id %" PRIu64 " len %u", bad, good, read, fr.kind, fr.request_id,
           fr.payload_len);
    hdr[0] ^= 1;
    printf(" magic %d big %d\n", geas_wire_frame_read(hdr, &fr), geas_wire_frame_write(1, 7, UINT32_MAX, hdr));
}

static void register_arena(void) {
    static GeasContractDesc desc;
    desc.name = "Arena";
    desc.shape_hash = 0x1111;
    desc.version = 1;
    printf("arena register %d\n", geas_register_contract_sized(g_rt, &desc, sizeof(desc)));
}

int main(int argc, char** argv) {
    uint32_t cases = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 10) : 3000;
    if (argc > 2) g_state ^= strtoull(argv[2], NULL, 10);
    GeasRuntimeConfig cfg = { .max_threads = 1 };
    if (geas_runtime_init(&cfg, &g_rt) != GEAS_OK) return 2;
    setvbuf(stdout, NULL, _IOFBF, 1 << 16);
    register_arena();
    arena_cycle();
    null_probes();
    for (uint32_t i = 0; i < cases; i++) {
        if (i % 250 == 249) arena_cycle();
        run_case(i);
    }
    diff_types_run(g_rt, cases / 6);
    diff_slots_run(g_rt, cases / 10);
    arena_cycle();
    size_t need = 0;
    printf("iname count %zu dump %d\n", geas_iname_count(g_rt), geas_iname_dump(g_rt, NULL, 0, &need));
    char* dump = malloc(need);
    printf("dump %d\n%s", geas_iname_dump(g_rt, dump, need, &need), dump);
    free(dump);
    geas_contract_break(g_arena);
    geas_contract_free(g_arena);
    geas_runtime_shutdown(g_rt);
    diff_release_all();
    printf("done\n");
    return 0;
}
