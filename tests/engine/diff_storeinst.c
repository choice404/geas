/* diff_store's recording backend and the Store calls an instance makes. The
 * recording backend runs SQLite underneath and prints every entry it is
 * called with, the SQL text whole, so the statements each engine builds are
 * compared byte for byte. The instance section signs a contract whose dsn
 * vow reaches that backend and walks every geas_store_* call whose ctx is
 * the instance, refusals among them */
#include "diff_store.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

/* ---- the recording backend ---- */

static const GeasStoreBackend* sq(void) {
    return geas_store_sqlite_backend();
}

static GeasStatus rec_open(void* user, const char* target, void** conn) {
    (void)user;
    printf("rec open\n");
    return sq()->open(NULL, target, conn);
}

static void rec_close(void* conn) {
    printf("rec close\n");
    sq()->close(conn);
}

static GeasStatus rec_park_put(void* conn, const GeasStoreParkRow* row) {
    printf("rec park_put %.*s\n", (int)row->key.len, (const char*)row->key.ptr);
    return sq()->park_put(conn, row);
}

static GeasStatus rec_park_get(void* conn, const GeasString* key, const GeasStoreAlloc* alloc,
                               GeasStoreParkRow* out, int* is_found) {
    printf("rec park_get %.*s\n", (int)key->len, (const char*)key->ptr);
    return sq()->park_get(conn, key, alloc, out, is_found);
}

static GeasStatus rec_park_take(void* conn, const GeasStoreParkRow* row, int* is_taken) {
    printf("rec park_take %.*s\n", (int)row->key.len, (const char*)row->key.ptr);
    return sq()->park_take(conn, row, is_taken);
}

static GeasStatus rec_begin(void* conn) {
    printf("rec begin\n");
    return sq()->begin(conn);
}

static GeasStatus rec_commit(void* conn) {
    printf("rec commit\n");
    return sq()->commit(conn);
}

static GeasStatus rec_rollback(void* conn) {
    printf("rec rollback\n");
    return sq()->rollback(conn);
}

static GeasStatus rec_reconcile(void* conn, const GeasSchemaDesc* schema) {
    printf("rec reconcile %s\n", schema && schema->table ? schema->table : "(null)");
    return sq()->reconcile(conn, schema);
}

static GeasStatus rec_row_find(void* conn, const GeasSchemaDesc* schema, const GeasValue* key,
                               const GeasStoreAlloc* alloc, GeasValue* row, int* is_found) {
    printf("rec row_find %s ", schema->table);
    ds_print_field(key);
    printf("\n");
    return sq()->row_find(conn, schema, key, alloc, row, is_found);
}

static GeasStatus rec_row_insert(void* conn, const GeasSchemaDesc* schema, const GeasValue* cols) {
    printf("rec row_insert %s\n", schema->table);
    return sq()->row_insert(conn, schema, cols);
}

static GeasStatus rec_row_update(void* conn, const GeasSchemaDesc* schema, const GeasValue* key,
                                 const GeasValue* cols) {
    printf("rec row_update %s\n", schema->table);
    return sq()->row_update(conn, schema, key, cols);
}

static GeasStatus rec_row_delete(void* conn, const GeasSchemaDesc* schema, const GeasValue* key) {
    printf("rec row_delete %s\n", schema->table);
    return sq()->row_delete(conn, schema, key);
}

static GeasStatus rec_exec(void* conn, const char* sql) {
    printf("rec exec %s\n", sql);
    return sq()->exec(conn, sql);
}

static GeasStatus rec_exec_params(void* conn, const char* sql, const GeasValue* params,
                                  size_t nparams, uint64_t* affected) {
    printf("rec exec_params %s n%zu\n", sql, nparams);
    return sq()->exec_params(conn, sql, params, nparams, affected);
}

static GeasStatus rec_query(void* conn, const char* sql, const GeasValue* params, size_t nparams,
                            const uint32_t* col_types, size_t ncols, const GeasStoreAlloc* alloc,
                            GeasValue* rows) {
    printf("rec query %s n%zu c%zu:", sql, nparams, ncols);
    for (size_t i = 0; i < nparams; i++) {
        printf(" ");
        ds_print_field(&params[i]);
    }
    printf("\n");
    return sq()->query(conn, sql, params, nparams, col_types, ncols, alloc, rows);
}

static const char* rec_error(void* conn) {
    return sq()->error(conn);
}

static void* rec_native(void* conn) {
    return sq()->native(conn);
}

const GeasStoreBackend* ds_rec_backend(void) {
    static const GeasStoreBackend b = {
        .size = sizeof(GeasStoreBackend), .open = rec_open, .close = rec_close,
        .park_put = rec_park_put, .park_get = rec_park_get, .park_take = rec_park_take,
        .begin = rec_begin, .commit = rec_commit, .rollback = rec_rollback,
        .reconcile = rec_reconcile, .row_find = rec_row_find, .row_insert = rec_row_insert,
        .row_update = rec_row_update, .row_delete = rec_row_delete, .exec = rec_exec,
        .exec_params = rec_exec_params, .query = rec_query, .error = rec_error,
        .native = rec_native,
    };
    return &b;
}

const GeasStoreBackend* ds_thin_backend(void) {
    static const GeasStoreBackend b = {
        .size = GEAS_STORE_BACKEND_V1_SIZE, .open = rec_open, .close = rec_close,
        .park_put = rec_park_put, .park_get = rec_park_get, .park_take = rec_park_take,
    };
    return &b;
}

/* ---- the instance ---- */

#define ISCHEMAS 2
#define ICOLS 4

static const char* ICOL_NAMES[ICOLS] = { "id", "qty", "amt", "tag" };
static GeasSchemaCol g_icols[ISCHEMAS][ICOLS];
static GeasSchemaDesc g_ischemas[ISCHEMAS];
static char g_dsn[4200];
static GeasVowDesc g_vow;
static GeasContractDesc g_desc;

static void shop_register(GeasRuntime* rt) {
    static const uint32_t TYPES[] = { GEAS_TY_INT, GEAS_TY_FLOAT, GEAS_TY_STRING, GEAS_TY_UINT,
                                      GEAS_TY_BOOL, GEAS_TY_CHAR };
    static const char* TABLES[ISCHEMAS] = { "orders", "lines" };
    for (int t = 0; t < ISCHEMAS; t++) {
        for (int i = 0; i < ICOLS; i++) {
            g_icols[t][i].name = ICOL_NAMES[i];
            g_icols[t][i].ty = i == 0 ? (t ? GEAS_TY_STRING : GEAS_TY_INT) : TYPES[ds_below(6)];
        }
        g_icols[t][1].ty = GEAS_TY_INT;
        g_icols[t][2].ty = GEAS_TY_FLOAT;
        g_ischemas[t] = (GeasSchemaDesc){ TABLES[t], ICOLS, g_icols[t] };
        printf("ischema %s id:%u tag:%u\n", TABLES[t], g_icols[t][0].ty, g_icols[t][3].ty);
    }
    snprintf(g_dsn, sizeof(g_dsn), "rec:%s", ds_path("inst.db"));
    g_vow.name = "dsn";
    g_vow.ty = GEAS_TY_STRING;
    g_vow.has_default = 1;
    g_vow.default_value = ds_str(g_dsn);
    g_desc.name = "Shop";
    g_desc.shape_hash = 0x5150;
    g_desc.version = 1;
    g_desc.nvows = 1;
    g_desc.vows = &g_vow;
    g_desc.nschemas = ISCHEMAS;
    g_desc.schemas = g_ischemas;
    printf("shop register %d\n", geas_register_contract_sized(rt, &g_desc, sizeof(g_desc)));
}

static void print_out(const char* label, GeasStatus st, const GeasValue* out) {
    char buf[8192];
    size_t need = 0;
    printf("%s -> %d", label, st);
    if (st == GEAS_OK && geas_value_render(out, buf, sizeof(buf), &need) == GEAS_OK) printf(" %s", buf);
    printf("\n");
}

/* A random value for column col of s, off type now and then */
static GeasValue col_value(const GeasSchemaDesc* s, uint32_t col) {
    if (ds_chance(3)) return ds_scalar(s->cols[col].ty == GEAS_TY_INT ? GEAS_TY_UINT : GEAS_TY_INT);
    return ds_scalar(s->cols[col].ty);
}

/* Random terms in terms[0..n), a refusal planted now and then */
static GeasValue g_vals[16];

static void terms_make(const GeasSchemaDesc* s, GeasStoreTerm* terms, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) {
        terms[i].col = ds_chance(2) ? ICOLS : ds_below(ICOLS);
        terms[i].cmp = ds_chance(2) ? 6 : ds_below(6);
        g_vals[i] = col_value(s, terms[i].col < ICOLS ? terms[i].col : 0);
        terms[i].value = ds_chance(1) ? NULL : &g_vals[i];
    }
}

static GeasValue row_record(GeasContract* c, const GeasSchemaDesc* s) {
    GeasValue rec;
    memset(&rec, 0, sizeof(rec));
    rec.ty = GEAS_TY_RECORD;
    uint32_t n = ds_chance(3) ? ICOLS - 1 : ICOLS;
    GeasValue* fields = (GeasValue*)geas_bytes(c, n * sizeof(GeasValue));
    for (uint32_t i = 0; i < n; i++) fields[i] = ds_scalar(s->cols[i].ty);
    if (fields[0].ty == GEAS_TY_INT) fields[0].as.i = ds_below(6);
    rec.as.list.data = fields;
    rec.as.list.len = n;
    rec.as.list.cap = n;
    return rec;
}

static void inst_write(GeasContract* c, const GeasSchemaDesc* s, uint32_t kind) {
    GeasValue out;
    GeasValue row = row_record(c, s);
    GeasValue key = ((GeasValue*)row.as.list.data)[0];
    if (kind == 0) print_out("insert", geas_store_insert(c, s, &row, &out), &out);
    else if (kind == 1) print_out("update", geas_store_update(c, s, &key, &row, &out), &out);
    else if (kind == 2) print_out("delete", geas_store_delete(c, s, &key, &out), &out);
    else print_out("find", geas_store_find(c, s, &key, &out), &out);
}

static void inst_where(GeasContract* c, const GeasSchemaDesc* s, uint32_t kind) {
    GeasStoreTerm terms[4];
    uint32_t n = ds_chance(3) ? 0 : 1 + ds_below(3);
    terms_make(s, terms, n);
    uint32_t order = ds_chance(3) ? ICOLS : ds_below(ICOLS);
    uint32_t desc = ds_chance(3) ? 2 : ds_below(2);
    GeasValue limit = ds_int(ds_chance(5) ? -1 : (int64_t)ds_below(4));
    GeasValue out;
    if (kind == 0) {
        uint32_t col = ds_below(ICOLS + 1);
        GeasValue v = col_value(s, col < ICOLS ? col : 0);
        print_out("query_eq", geas_store_query_eq(c, s, col, &v, &out), &out);
    } else if (kind == 1) {
        print_out("query_where", geas_store_query_where(c, s, terms, n, &out), &out);
    } else if (kind == 2) {
        print_out("query_ordered", geas_store_query_ordered(c, s, terms, n, order, desc, &out), &out);
    } else if (kind == 3) {
        print_out("query_page", geas_store_query_page(c, s, terms, n, order, desc, &limit, &out), &out);
    } else if (kind == 4) {
        print_out("count_where", geas_store_count_where(c, s, terms, n, &out), &out);
    } else {
        uint32_t col = ds_below(ICOLS);
        print_out("sum_where", geas_store_sum_where(c, s, col, terms, n, &out), &out);
    }
}

static void inst_any(GeasContract* c, const GeasSchemaDesc* s, uint32_t kind) {
    GeasStoreTerm terms[8];
    uint32_t lens[3];
    uint32_t ngroups = ds_chance(3) ? 0 : 1 + ds_below(3);
    uint32_t total = 0;
    for (uint32_t g = 0; g < ngroups; g++) {
        lens[g] = ds_chance(2) ? 0 : 1 + ds_below(2);
        total += lens[g];
    }
    terms_make(s, terms, total);
    GeasValue out;
    uint32_t col = ds_below(ICOLS);
    if (kind == 0) {
        uint32_t order = ds_chance(40) ? GEAS_STORE_NO_ORDER : ds_below(ICOLS + 1);
        GeasValue limit = ds_int(ds_chance(5) ? -1 : (int64_t)ds_below(4));
        const GeasValue* lp = ds_chance(50) ? &limit : NULL;
        print_out("select", geas_store_select(c, s, terms, lens, ngroups, order, ds_below(2), lp, &out), &out);
    } else if (kind == 1) {
        print_out("count_any", geas_store_count_any(c, s, terms, lens, ngroups, &out), &out);
    } else if (kind == 2) {
        print_out("sum_any", geas_store_sum_any(c, s, col, terms, lens, ngroups, &out), &out);
    } else {
        uint32_t agg = ds_below(4);
        print_out("agg_any", geas_store_agg_any(c, s, agg, col, terms, lens, ngroups, &out), &out);
    }
}

/* The pointers a call refuses before it reads anything */
static void inst_refusals(GeasContract* c) {
    GeasValue out;
    GeasValue key = ds_int(1);
    GeasSchemaDesc copy = g_ischemas[0];
    GeasStoreTerm term = { 0, 0, &key };
    uint32_t len = 1;
    printf("inst null %d %d %d %d\n", geas_store_find(NULL, &g_ischemas[0], &key, &out),
           geas_store_find(c, NULL, &key, &out), geas_store_find(c, &g_ischemas[0], NULL, &out),
           geas_store_find(c, &g_ischemas[0], &key, NULL));
    printf("inst foreign %d %d %d\n", geas_store_find(c, &copy, &key, &out),
           geas_store_select(c, &copy, &term, &len, 1, GEAS_STORE_NO_ORDER, 0, NULL, &out),
           geas_store_agg_any(c, &copy, 0, 0, &term, &len, 1, &out));
    printf("inst page null limit %d\n", geas_store_query_page(c, &g_ischemas[0], &term, 1, 0, 0, NULL, &out));
}

void ds_instance_run(GeasRuntime* rt, uint32_t cases) {
    if (cases == 0) return;
    shop_register(rt);
    GeasContract* c = NULL;
    printf("shop sign -> %d\n", geas_contract_sign(rt, "Shop", NULL, 0, 0, &c));
    if (!c) return;
    inst_refusals(c);
    for (uint32_t i = 0; i < cases; i++) {
        const GeasSchemaDesc* s = &g_ischemas[ds_below(ISCHEMAS)];
        uint32_t kind = ds_below(14);
        if (kind < 4) inst_write(c, s, kind);
        else if (kind < 10) inst_where(c, s, kind - 4);
        else inst_any(c, s, kind - 10);
    }
    printf("shop break -> %d\n", geas_contract_break(c));
    geas_contract_free(c);
}
