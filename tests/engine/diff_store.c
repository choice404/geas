/* diff_store: the store surface through the public ABI, printed as text. A
 * seeded walk of keyed row writes and reads, raw queries, transactions, and
 * refusals over random schemas; park rows written, read, and taken, an
 * older park table brought forward, and the 1.0.0 fixture read; the backend
 * seam's registration rules and a recording backend that prints the SQL
 * and the entries it sees; then every file dumped through SQLite itself,
 * the park generation aside. Run against the C engine and the C++ engine,
 * the two outputs must be identical.
 *
 *   diff_store DIR [cases] [instance]
 *
 * instance adds the Store calls an instance makes, diff_storeinst.c */
#include "diff_store.h"

#include "sqlite3.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

static uint64_t g_state = 0x2545F4914F6CDD1Dull;
static const char* g_dir;

uint64_t ds_next(void) {
    g_state ^= g_state >> 12;
    g_state ^= g_state << 25;
    g_state ^= g_state >> 27;
    return g_state * 0x2545F4914F6CDD1Dull;
}

uint32_t ds_below(uint32_t n) {
    return n ? (uint32_t)(ds_next() % n) : 0;
}

int ds_chance(uint32_t percent) {
    return ds_below(100) < percent;
}

const char* ds_path(const char* name) {
    static char path[4096];
    snprintf(path, sizeof(path), "%s/%s", g_dir, name);
    return path;
}

/* ---- the scratch arena ---- */

typedef struct Chunk {
    struct Chunk* next;
    uint64_t pad;
} Chunk;

static Chunk* g_chunks;
static uint64_t g_budget;

static uint8_t* scratch_bytes(void* ctx, uint64_t n) {
    if (ctx && n > g_budget) return NULL;
    if (ctx) g_budget -= n;
    Chunk* c = malloc(sizeof(Chunk) + (size_t)n);
    if (!c) {
        fprintf(stderr, "diff_store: out of memory\n");
        exit(2);
    }
    c->next = g_chunks;
    g_chunks = c;
    return (uint8_t*)(c + 1);
}

GeasStoreAlloc ds_alloc(void) {
    GeasStoreAlloc a = { scratch_bytes, NULL };
    return a;
}

GeasStoreAlloc ds_alloc_limited(uint64_t budget) {
    g_budget = budget;
    GeasStoreAlloc a = { scratch_bytes, &g_budget };
    return a;
}

void ds_scratch_reset(void) {
    while (g_chunks) {
        Chunk* next = g_chunks->next;
        free(g_chunks);
        g_chunks = next;
    }
}

/* ---- values ---- */

static const int64_t INTS[] = { 0, 1, -1, 2, 3, 7, -40, INT64_MIN, INT64_MAX };
static const double FLOATS[] = { 0.0, -0.0, 1.5, -2.25, 1e300, 3.25, 100.0 };
static const char* STRS[] = { "", "a", "bob", "'; drop table t0; --", "zz", "\xc3\xa9t\xc3\xa9" };
static const uint32_t SCALARS[] = { GEAS_TY_INT, GEAS_TY_UINT, GEAS_TY_FLOAT, GEAS_TY_BOOL,
                                    GEAS_TY_BYTE, GEAS_TY_CHAR, GEAS_TY_STRING };

GeasValue ds_int(int64_t i) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_INT;
    v.as.i = i;
    return v;
}

GeasValue ds_str(const char* s) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_STRING;
    v.as.s.ptr = (uint8_t*)s;
    v.as.s.len = strlen(s);
    return v;
}

GeasValue ds_scalar(uint32_t ty) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = ty;
    switch (ty) {
    case GEAS_TY_INT: v.as.i = INTS[ds_below(9)]; break;
    case GEAS_TY_UINT: v.as.u = ds_chance(30) ? UINT64_MAX - ds_below(3) : ds_below(5); break;
    case GEAS_TY_FLOAT: v.as.f = FLOATS[ds_below(7)]; break;
    case GEAS_TY_BOOL: v.as.b = (uint8_t)ds_below(2); break;
    case GEAS_TY_BYTE: v.as.b = (uint8_t)(ds_chance(50) ? ds_below(4) : 250 + ds_below(6)); break;
    case GEAS_TY_CHAR: v.as.ch = ds_chance(50) ? 'a' + ds_below(3) : 0x1F600 + ds_below(2); break;
    case GEAS_TY_STRING: v = ds_str(STRS[ds_below(6)]); break;
    default: break;
    }
    return v;
}

void ds_print_field(const GeasValue* f) {
    switch (f->ty) {
    case GEAS_TY_INT: printf("i:%" PRId64, f->as.i); break;
    case GEAS_TY_UINT: printf("u:%" PRIu64, f->as.u); break;
    case GEAS_TY_FLOAT: {
        uint64_t bits;
        memcpy(&bits, &f->as.f, 8);
        printf("f:%016" PRIx64, bits);
        break;
    }
    case GEAS_TY_BOOL: printf("b:%u", (unsigned)f->as.b); break;
    case GEAS_TY_BYTE: printf("y:%u", (unsigned)f->as.b); break;
    case GEAS_TY_CHAR: printf("c:%u", (unsigned)f->as.ch); break;
    case GEAS_TY_STRING:
        printf("s:");
        for (uint64_t i = 0; i < f->as.s.len; i++) printf("%02x", f->as.s.ptr[i]);
        break;
    default: printf("?%u", f->ty); break;
    }
}

void ds_print_rows(const char* label, const GeasValue* rows) {
    printf("%s ty %u len %" PRIu64 "\n", label, rows->ty, rows->as.list.len);
    const GeasValue* rec = (const GeasValue*)rows->as.list.data;
    for (uint64_t r = 0; r < rows->as.list.len; r++) {
        const GeasValue* fields = (const GeasValue*)rec[r].as.list.data;
        printf("  row ty %u", rec[r].ty);
        for (uint64_t c = 0; c < rec[r].as.list.len; c++) {
            printf(" ");
            ds_print_field(&fields[c]);
        }
        printf("\n");
    }
}

/* ---- the schemas ---- */

#define NTABLES 3
#define MAXCOLS 5

static const char* COL_NAMES[MAXCOLS] = { "k", "a", "b", "c", "d" };
static const char* TABLE_NAMES[NTABLES] = { "t0", "t1", "t2" };
static GeasSchemaCol g_cols[NTABLES][MAXCOLS];
static GeasSchemaDesc g_schemas[NTABLES];

static void schemas_make(void) {
    static const uint32_t KEYS[] = { GEAS_TY_INT, GEAS_TY_STRING, GEAS_TY_UINT, GEAS_TY_CHAR };
    for (int t = 0; t < NTABLES; t++) {
        uint32_t ncols = 2 + ds_below(MAXCOLS - 1);
        for (uint32_t i = 0; i < ncols; i++) {
            g_cols[t][i].name = COL_NAMES[i];
            g_cols[t][i].ty = i == 0 ? KEYS[ds_below(4)] : SCALARS[ds_below(7)];
        }
        g_schemas[t].table = TABLE_NAMES[t];
        g_schemas[t].ncols = ncols;
        g_schemas[t].cols = g_cols[t];
        printf("schema %s", TABLE_NAMES[t]);
        for (uint32_t i = 0; i < ncols; i++) printf(" %s:%u", COL_NAMES[i], g_cols[t][i].ty);
        printf("\n");
    }
}

/* A random row of schema s into cols, its key drawn from a small pool */
static void row_make(const GeasSchemaDesc* s, GeasValue* cols) {
    for (uint32_t i = 0; i < s->ncols; i++) cols[i] = ds_scalar(s->cols[i].ty);
}

/* ---- the keyed rows and raw SQL ---- */

static const char* OPS[] = { "=", "<>", "<", "<=", ">", ">=" };

static void op_query(GeasStore* st, const GeasSchemaDesc* s) {
    char sql[256];
    uint32_t col = ds_below(s->ncols);
    int n = snprintf(sql, sizeof(sql), "SELECT ");
    for (uint32_t i = 0; i < s->ncols; i++)
        n += snprintf(sql + n, sizeof(sql) - n, "%s%s", i ? ", " : "", s->cols[i].name);
    snprintf(sql + n, sizeof(sql) - n, " FROM %s WHERE %s %s ?1 ORDER BY k", s->table,
             s->cols[col].name, OPS[ds_below(6)]);
    uint32_t types[MAXCOLS];
    for (uint32_t i = 0; i < s->ncols; i++) types[i] = s->cols[i].ty;
    GeasValue param = ds_scalar(s->cols[col].ty);
    GeasStoreAlloc alloc = ds_alloc();
    GeasValue rows;
    GeasStatus r = geas_store_query(st, sql, &param, 1, types, NULL, s->ncols, &alloc, &rows);
    printf("query %s -> %d\n", sql, r);
    if (r == GEAS_OK) ds_print_rows("rows", &rows);
}

static void op_keyed(GeasStore* st, const GeasSchemaDesc* s) {
    GeasValue cols[MAXCOLS];
    row_make(s, cols);
    uint32_t kind = ds_below(5);
    if (kind == 0 || kind == 1) {
        printf("insert %s -> %d\n", s->table, geas_store_row_insert(st, s, cols));
    } else if (kind == 2) {
        GeasValue key = ds_scalar(s->cols[0].ty);
        printf("update %s -> %d\n", s->table, geas_store_row_update(st, s, &key, cols));
    } else if (kind == 3) {
        printf("delete %s -> %d\n", s->table, geas_store_row_delete(st, s, &cols[0]));
    } else {
        GeasStoreAlloc alloc = ds_alloc();
        GeasValue row;
        int found = -1;
        GeasStatus r = geas_store_row_find(st, s, &cols[0], &alloc, &row, &found);
        printf("find %s -> %d found %d\n", s->table, r, found);
        if (r == GEAS_OK && found) {
            GeasValue list = { .ty = GEAS_TY_LIST };
            list.as.list.data = &row;
            list.as.list.len = 1;
            ds_print_rows("row", &list);
        }
    }
}

static void op_exec(GeasStore* st, const GeasSchemaDesc* s) {
    char sql[128];
    uint32_t col = 1 + ds_below(s->ncols - 1);
    snprintf(sql, sizeof(sql), "UPDATE %s SET %s=?1 WHERE k %s ?2", s->table,
             s->cols[col].name, OPS[ds_below(6)]);
    GeasValue params[2] = { ds_scalar(s->cols[col].ty), ds_scalar(s->cols[0].ty) };
    uint64_t affected = 0;
    GeasStatus r = geas_store_exec_params(st, sql, params, 2, &affected);
    printf("exec %s -> %d affected %" PRIu64 "\n", sql, r, affected);
}

static void op_txn(GeasStore* st) {
    uint32_t kind = ds_below(4);
    if (kind == 0) printf("begin -> %d\n", geas_store_begin(st));
    else if (kind == 1) printf("commit -> %d\n", geas_store_commit(st));
    else if (kind == 2) printf("rollback -> %d\n", geas_store_rollback(st));
    else printf("exec begin -> %d\n", geas_store_exec(st, ds_chance(50) ? "BEGIN" : "COMMIT"));
}

/* One refusal: broken SQL, a count that disagrees, a non scalar, an alloc
 * that runs dry, a column count that disagrees */
static void op_fault(GeasStore* st, const GeasSchemaDesc* s) {
    uint32_t types[MAXCOLS] = { GEAS_TY_INT, GEAS_TY_INT, GEAS_TY_INT, GEAS_TY_INT, GEAS_TY_INT };
    GeasValue rows;
    GeasValue bad = ds_int(1);
    switch (ds_below(7)) {
    case 0:
        printf("fault sql -> %d\n", geas_store_exec(st, "SELEC nonsense"));
        printf("error %s\n", geas_store_error(st) ? geas_store_error(st) : "(null)");
        break;
    case 1:
        printf("fault count -> %d\n", geas_store_exec_params(st, "SELECT ?1, ?2", &bad, 1, NULL));
        break;
    case 2:
        bad.ty = GEAS_TY_LIST;
        printf("fault param -> %d\n", geas_store_exec_params(st, "SELECT ?1", &bad, 1, NULL));
        break;
    case 3: {
        GeasStoreAlloc alloc = ds_alloc_limited(ds_below(200));
        GeasStatus r = geas_store_query(st, "SELECT k, k FROM t0 ORDER BY k", NULL, 0, types,
                                        NULL, 2, &alloc, &rows);
        printf("fault alloc -> %d len %" PRIu64 "\n", r, rows.as.list.len);
        break;
    }
    case 4: {
        GeasStoreAlloc alloc = ds_alloc();
        types[1] = GEAS_TY_TUPLE;
        printf("fault coltype -> %d\n",
               geas_store_query(st, "SELECT 1, 2", NULL, 0, types, NULL, 2, &alloc, &rows));
        break;
    }
    case 5: {
        GeasStoreAlloc alloc = ds_alloc();
        printf("fault ncols -> %d\n",
               geas_store_query(st, "SELECT 1, 2", NULL, 0, types, NULL, 3, &alloc, &rows));
        break;
    }
    default: {
        GeasSchemaCol cols[2] = { { "k", s->cols[0].ty }, { "zz", GEAS_TY_INT } };
        GeasSchemaDesc other = { s->table, 2, cols };
        printf("fault reconcile -> %d\n", geas_store_reconcile(st, &other));
        break;
    }
    }
}

static void driver_run(uint32_t cases) {
    GeasStore* st = NULL;
    printf("open main -> %d\n", geas_store_open(ds_path("main.db"), &st));
    if (!st) return;
    printf("native %d\n", geas_store_native(st) != NULL);
    schemas_make();
    for (int t = 0; t < NTABLES; t++) {
        printf("reconcile %d -> %d\n", t, geas_store_reconcile(st, &g_schemas[t]));
        printf("reconcile again %d -> %d\n", t, geas_store_reconcile(st, &g_schemas[t]));
    }
    for (uint32_t i = 0; i < cases; i++) {
        const GeasSchemaDesc* s = &g_schemas[ds_below(NTABLES)];
        uint32_t kind = ds_below(100);
        if (kind < 50) op_keyed(st, s);
        else if (kind < 70) op_query(st, s);
        else if (kind < 80) op_exec(st, s);
        else if (kind < 90) op_txn(st);
        else op_fault(st, s);
        ds_scratch_reset();
    }
    printf("rollback at close -> %d\n", geas_store_rollback(st));
    geas_store_close(st);
}

/* ---- the schema refusals ---- */

static void schema_faults(void) {
    GeasStore* st = NULL;
    printf("open schema -> %d\n", geas_store_open(ds_path("schema.db"), &st));
    GeasSchemaCol good[2] = { { "k", GEAS_TY_INT }, { "v", GEAS_TY_STRING } };
    GeasSchemaCol odd[2] = { { "k", GEAS_TY_INT }, { "v w", GEAS_TY_STRING } };
    GeasSchemaCol deep[2] = { { "k", GEAS_TY_INT }, { "v", GEAS_TY_LIST } };
    GeasSchemaDesc cases[] = {
        { "s0", 0, good }, { "s 1", 2, good }, { "s2", 2, odd }, { "s3", 2, deep },
        { NULL, 2, good }, { "s5", 2, good }, { "s5", 1, good },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        printf("schema fault %zu -> %d\n", i, geas_store_reconcile(st, &cases[i]));
    GeasValue one = ds_int(1);
    printf("row empty schema -> %d\n", geas_store_row_insert(st, &cases[0], &one));
    geas_store_close(st);
}

/* ---- the park rows ---- */

static uint8_t g_blob[8][16];

static GeasString blob_make(int slot) {
    uint32_t n = ds_below(12);
    for (uint32_t i = 0; i < n; i++) g_blob[slot][i] = (uint8_t)ds_below(256);
    GeasString s = { n ? g_blob[slot] : NULL, n };
    return s;
}

static const char* PARK_KEYS[] = { "alpha", "beta", "gamma", "" };

static GeasStoreParkRow park_make(void) {
    GeasStoreParkRow r;
    memset(&r, 0, sizeof(r));
    const char* key = PARK_KEYS[ds_below(4)];
    r.key.ptr = (uint8_t*)key;
    r.key.len = strlen(key);
    r.contract = ds_str(STRS[ds_below(6)]).as.s;
    r.version = (int64_t)ds_below(5);
    r.shape_hash = ds_next();
    r.state = (int64_t)ds_below(6);
    r.signed_at = INTS[ds_below(9)];
    r.vows = blob_make(0);
    r.latches = blob_make(1);
    r.errs = blob_make(2);
    r.subtxn = blob_make(3);
    r.flow = blob_make(4);
    r.gen = (int64_t)ds_next();
    return r;
}

static void print_str(const char* label, GeasString s) {
    printf(" %s:", label);
    for (uint64_t i = 0; i < s.len; i++) printf("%02x", s.ptr[i]);
}

static void park_print(const GeasStoreParkRow* r) {
    print_str("key", r->key);
    print_str("contract", r->contract);
    printf(" v%" PRId64 " h%016" PRIx64 " s%" PRId64 " t%" PRId64, r->version, r->shape_hash,
           r->state, r->signed_at);
    print_str("vows", r->vows);
    print_str("latches", r->latches);
    print_str("errs", r->errs);
    print_str("subtxn", r->subtxn);
    print_str("flow", r->flow);
    printf(" gen odd %d\n", (int)(r->gen & 1));
}

static void park_get_take(GeasStore* st, GeasString key) {
    GeasStoreAlloc alloc = ds_alloc();
    GeasStoreParkRow got;
    int found = -1;
    GeasStatus r = geas_store_park_get(st, &key, &alloc, &got, &found);
    printf("park get -> %d found %d", r, found);
    if (r != GEAS_OK || !found) {
        printf("\n");
        return;
    }
    park_print(&got);
    int taken = -1;
    if (ds_chance(30)) {
        GeasStoreParkRow stale = got;
        stale.gen ^= 2;
        if (ds_chance(50)) stale.state++;
        printf("park take stale -> %d", geas_store_park_take(st, &stale, &taken));
        printf(" taken %d\n", taken);
    }
    if (ds_chance(60)) {
        printf("park take -> %d", geas_store_park_take(st, &got, &taken));
        printf(" taken %d\n", taken);
    }
}

static void park_run(uint32_t cases) {
    GeasStore* st = NULL;
    printf("open park -> %d\n", geas_store_open(ds_path("park.db"), &st));
    if (!st) return;
    for (uint32_t i = 0; i < cases; i++) {
        GeasStoreParkRow row = park_make();
        if (ds_chance(50)) printf("park put -> %d\n", geas_store_park_put(st, &row));
        park_get_take(st, row.key);
        ds_scratch_reset();
    }
    geas_store_close(st);
}

/* A park table from before the flow and gen columns, brought forward by
 * the first read, its row taken by content and generation 0 */
static void park_old(void) {
    GeasStore* st = NULL;
    printf("open old -> %d\n", geas_store_open(ds_path("old.db"), &st));
    if (!st) return;
    printf("old ddl -> %d\n", geas_store_exec(st,
        "CREATE TABLE geas_park (pkey TEXT PRIMARY KEY, contract TEXT, version INTEGER, "
        "shape_hash INTEGER, state INTEGER, signed_at INTEGER, vows BLOB, latches BLOB, "
        "errs BLOB, subtxn BLOB)"));
    printf("old row -> %d\n", geas_store_exec(st,
        "INSERT INTO geas_park VALUES (CAST('old' AS BLOB), CAST('Old' AS BLOB), 1, 5, 2, 7, "
        "x'0102', NULL, x'', x'03')"));
    GeasString key = { (uint8_t*)"old", 3 };
    park_get_take(st, key);
    GeasStoreAlloc alloc = ds_alloc();
    GeasStoreParkRow got;
    int found = -1;
    printf("old again -> %d", geas_store_park_get(st, &key, &alloc, &got, &found));
    printf(" found %d\n", found);
    ds_scratch_reset();
    geas_store_close(st);
}

/* The 1.0.0 fixture copied in, every row read back */
static void park_fixture(void) {
    FILE* in = fopen("tests/store/park_rows.db", "rb");
    FILE* out = fopen(ds_path("fixture.db"), "wb");
    if (!in || !out) {
        fprintf(stderr, "diff_store: fixture copy\n");
        exit(2);
    }
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) fwrite(buf, 1, n, out);
    fclose(in);
    fclose(out);
    GeasStore* st = NULL;
    printf("open fixture -> %d\n", geas_store_open(ds_path("fixture.db"), &st));
    static const char* keys[] = { "course", "ledger", "missing" };
    for (int i = 0; i < 3; i++) {
        GeasString key = { (uint8_t*)keys[i], strlen(keys[i]) };
        GeasStoreAlloc alloc = ds_alloc();
        GeasStoreParkRow got;
        int found = -1;
        printf("fixture %s -> %d found %d", keys[i],
               geas_store_park_get(st, &key, &alloc, &got, &found), found);
        if (found) park_print(&got);
        else printf("\n");
        ds_scratch_reset();
    }
    geas_store_close(st);
}

/* ---- the null probes ---- */

static void null_probes(void) {
    GeasStore* st = (GeasStore*)1;
    GeasValue rows;
    int flag = 0;
    GeasStoreParkRow row;
    memset(&row, 0, sizeof(row));
    printf("null open %d %d\n", geas_store_open(NULL, NULL), geas_store_open(NULL, &st));
    printf("null open out %d\n", st == NULL);
    printf("null open_rt %d %d\n", geas_store_open_rt(NULL, "x", &st), geas_store_open_rt(NULL, "x", NULL));
    printf("null exec %d %d\n", geas_store_exec(NULL, "x"), geas_store_exec_params(NULL, "x", NULL, 0, NULL));
    printf("null query %d %d\n", geas_store_query(NULL, "x", NULL, 0, NULL, NULL, 0, NULL, NULL),
           geas_store_query(NULL, "x", NULL, 0, NULL, NULL, 0, NULL, &rows));
    printf("null txn %d %d %d %d\n", geas_store_reconcile(NULL, NULL), geas_store_begin(NULL),
           geas_store_commit(NULL), geas_store_rollback(NULL));
    printf("null park %d %d %d\n", geas_store_park_put(NULL, &row),
           geas_store_park_get(NULL, NULL, NULL, NULL, NULL), geas_store_park_take(NULL, &row, &flag));
    printf("null rows %d %d %d %d\n", geas_store_row_find(NULL, NULL, NULL, NULL, NULL, NULL),
           geas_store_row_insert(NULL, NULL, NULL), geas_store_row_update(NULL, NULL, NULL, NULL),
           geas_store_row_delete(NULL, NULL, NULL));
    printf("null words %d %d\n", geas_store_native(NULL) == NULL, geas_store_error(NULL) == NULL);
    printf("null register %d\n", geas_store_register_backend(NULL, NULL, NULL, NULL));
    geas_store_close(NULL);
    const GeasStoreBackend* b = geas_store_sqlite_backend();
    printf("sqlite backend size %u full %d\n", b ? b->size : 0,
           b && b->open && b->close && b->park_put && b->park_get && b->park_take && b->begin &&
               b->commit && b->rollback && b->reconcile && b->row_find && b->row_insert &&
               b->row_update && b->row_delete && b->exec && b->exec_params && b->query &&
               b->error && b->native);
}

/* ---- the seam ---- */

static void seam_register(GeasRuntime* rt) {
    GeasStoreBackend b = *ds_rec_backend();
    printf("reg rec -> %d\n", geas_store_register_backend(rt, "rec", &b, NULL));
    printf("reg dup -> %d\n", geas_store_register_backend(rt, "rec", &b, NULL));
    printf("reg thin -> %d\n", geas_store_register_backend(rt, "thin", ds_thin_backend(), NULL));
    static const char* bad[] = { "sqlite", "file", "", "Kv", "9kv", "k v", "kv:",
                                 "abcdefghijklmnopqrstuvwxyzabcdefg", "a+b-c.d" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        printf("reg %s -> %d\n", bad[i], geas_store_register_backend(rt, bad[i], &b, NULL));
    GeasStoreBackend shortb = b;
    shortb.size = GEAS_STORE_BACKEND_V1_SIZE - 1;
    printf("reg short -> %d\n", geas_store_register_backend(rt, "short", &shortb, NULL));
    GeasStoreBackend nopark = b;
    nopark.park_take = NULL;
    printf("reg nopark -> %d\n", geas_store_register_backend(rt, "nopark", &nopark, NULL));
    GeasStoreBackend longb = b;
    longb.size = sizeof(b) + 64;
    printf("reg long -> %d\n", geas_store_register_backend(rt, "long", &longb, NULL));
}

static void seam_calls(GeasRuntime* rt) {
    char dsn[4200];
    GeasStore* st = NULL;
    snprintf(dsn, sizeof(dsn), "rec:%s", ds_path("rec.db"));
    printf("open rec -> %d\n", geas_store_open_rt(rt, dsn, &st));
    if (!st) return;
    printf("rec native %d error %d\n", geas_store_native(st) != NULL, geas_store_error(st) != NULL);
    for (int t = 0; t < NTABLES; t++) printf("rec reconcile -> %d\n", geas_store_reconcile(st, &g_schemas[t]));
    for (int i = 0; i < 24; i++) {
        const GeasSchemaDesc* s = &g_schemas[ds_below(NTABLES)];
        if (ds_chance(70)) op_keyed(st, s);
        else op_txn(st);
        ds_scratch_reset();
    }
    GeasStoreParkRow row = park_make();
    printf("rec park put -> %d\n", geas_store_park_put(st, &row));
    park_get_take(st, row.key);
    ds_scratch_reset();
    geas_store_close(st);
    snprintf(dsn, sizeof(dsn), "thin:%s", ds_path("thin.db"));
    printf("open thin -> %d\n", geas_store_open_rt(rt, dsn, &st));
    if (!st) return;
    printf("thin native %d error %d\n", geas_store_native(st) == NULL, geas_store_error(st) == NULL);
    GeasValue cols[MAXCOLS];
    row_make(&g_schemas[0], cols);
    printf("thin %d %d %d %d %d\n", geas_store_exec(st, "BEGIN"), geas_store_begin(st),
           geas_store_reconcile(st, &g_schemas[0]), geas_store_row_insert(st, &g_schemas[0], cols),
           geas_store_exec_params(st, "SELECT 1", NULL, 0, NULL));
    geas_store_close(st);
    snprintf(dsn, sizeof(dsn), "sqlite:%s", ds_path("prefixed.db"));
    printf("open prefixed -> %d\n", geas_store_open_rt(rt, dsn, &st));
    printf("prefixed ddl -> %d\n", geas_store_exec(st, "CREATE TABLE p(x INTEGER)"));
    geas_store_close(st);
}

static void seam_run(uint32_t cases) {
    GeasRuntimeConfig cfg = { .max_threads = 1 };
    GeasRuntime* rt = NULL;
    if (geas_runtime_init(&cfg, &rt) != GEAS_OK) exit(2);
    seam_register(rt);
    seam_calls(rt);
    ds_instance_run(rt, cases);
    printf("freeze -> %d\n", geas_runtime_freeze(rt));
    printf("reg frozen -> %d\n", geas_store_register_backend(rt, "late", ds_rec_backend(), NULL));
    geas_runtime_shutdown(rt);
}

/* ---- the files, read by SQLite alone ---- */

static void dump_cell(sqlite3_stmt* stmt, int i) {
    switch (sqlite3_column_type(stmt, i)) {
    case SQLITE_INTEGER: printf(" i%lld", (long long)sqlite3_column_int64(stmt, i)); break;
    case SQLITE_FLOAT: {
        double f = sqlite3_column_double(stmt, i);
        uint64_t bits;
        memcpy(&bits, &f, 8);
        printf(" f%016" PRIx64, bits);
        break;
    }
    case SQLITE_NULL: printf(" null"); break;
    default: {
        const uint8_t* p = sqlite3_column_blob(stmt, i);
        int n = sqlite3_column_bytes(stmt, i);
        printf(" %c", sqlite3_column_type(stmt, i) == SQLITE_TEXT ? 't' : 'x');
        for (int k = 0; k < n; k++) printf("%02x", p[k]);
    }
    }
}

static void dump_table(sqlite3* db, const char* table) {
    char sql[256];
    snprintf(sql, sizeof(sql), "SELECT * FROM %s ORDER BY rowid", table);
    sqlite3_stmt* stmt = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        printf("  unreadable\n");
        return;
    }
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        printf(" ");
        for (int i = 0; i < sqlite3_column_count(stmt); i++) {
            if (strcmp(sqlite3_column_name(stmt, i), "gen") == 0) {
                long long gen = sqlite3_column_int64(stmt, i);
                printf(" gen%s", sqlite3_column_type(stmt, i) == SQLITE_NULL ? "null" : (gen & 1) ? "odd" : "even");
                continue;
            }
            dump_cell(stmt, i);
        }
        printf("\n");
    }
    sqlite3_finalize(stmt);
}

static void dump_file(const char* name) {
    GeasStore* st = NULL;
    printf("dump %s -> %d\n", name, geas_store_open(ds_path(name), &st));
    sqlite3* db = st ? geas_store_native(st) : NULL;
    sqlite3_stmt* stmt = NULL;
    if (!db || sqlite3_prepare_v2(db, "SELECT name, sql FROM sqlite_master ORDER BY name", -1,
                                  &stmt, NULL) != SQLITE_OK) {
        geas_store_close(st);
        return;
    }
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        const char* table = (const char*)sqlite3_column_text(stmt, 0);
        const char* sql = (const char*)sqlite3_column_text(stmt, 1);
        printf(" %s: %s\n", table, sql ? sql : "(none)");
        if (sql) dump_table(db, table);
    }
    sqlite3_finalize(stmt);
    geas_store_close(st);
}

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: diff_store DIR [cases] [instance]\n");
        return 2;
    }
    g_dir = argv[1];
    uint32_t cases = argc > 2 ? (uint32_t)strtoul(argv[2], NULL, 10) : 2000;
    int is_instance = argc > 3 && strcmp(argv[3], "instance") == 0;
    setvbuf(stdout, NULL, _IOFBF, 1 << 16);
    null_probes();
    driver_run(cases);
    schema_faults();
    park_run(cases / 4);
    park_old();
    park_fixture();
    seam_run(is_instance ? cases / 2 : 0);
    static const char* files[] = { "main.db", "schema.db", "park.db", "old.db", "fixture.db",
                                   "rec.db", "thin.db", "prefixed.db", "inst.db" };
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) dump_file(files[i]);
    printf("done\n");
    return 0;
}
