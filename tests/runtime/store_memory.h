/* store_memory.h: a store backend that keeps every row in process memory,
 * the second backend the store seam gates stand behind the built in SQLite.
 * It is no database: the park row lives in a list keyed by its key bytes,
 * and a schema's rows in a list keyed by their first column, so it carries
 * the structured entries of the backend table and leaves every SQL entry
 * NULL. A Store call that needs SQL, a predicate query, an ordered or paged
 * query, or an aggregate, is refused GEAS_ERR_STORE by the seam.
 *
 * One MemStore is one process's worth of databases, named by the text a dsn
 * carries past "mem:", so two runtimes registering the same MemStore see the
 * same rows and a row one parks the other claims. A transaction is a
 * snapshot of the database's tables taken at begin: commit drops it and
 * rollback, or a close with the transaction still open, puts it back. The
 * park list sits outside every snapshot, the way a park opens a connection
 * of its own. Every database has its own lock, so connections on many
 * threads are safe; one connection is one thread's at a time, as the seam
 * promises.
 *
 * Everything is static, each gate takes its own copy. */

#ifndef GEAS_TEST_STORE_MEMORY_H
#define GEAS_TEST_STORE_MEMORY_H

#include <geas/geas_store.h>

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* One park row, every blob its own heap */
typedef struct MemPark {
    GeasStoreParkRow row;
} MemPark;

/* One row of a table, ncols scalar values, string bytes owned */
typedef struct MemRow {
    GeasValue* cols;
} MemRow;

typedef struct MemTable {
    char*      name;
    uint32_t   ncols;
    char**     col_names;
    uint32_t*  col_types;
    MemRow*    rows;
    size_t     nrows;
} MemTable;

typedef struct MemTables {
    MemTable* tables;
    size_t    ntables;
} MemTables;

typedef struct MemDb {
    char*           name;
    pthread_mutex_t mu;
    MemPark*        parks;
    size_t          nparks;
    MemTables       data;
    uint64_t        gen_state;
    struct MemDb*   next;
} MemDb;

typedef struct MemStore {
    pthread_mutex_t mu;
    MemDb*          dbs;
} MemStore;

typedef struct MemConn {
    MemDb*    db;
    int       is_in_txn;
    MemTables snapshot;
    char      error[96];
} MemConn;

/* ---- owned copies ---- */

static GeasString mem_blob_dup(GeasString s) {
    GeasString out = { NULL, s.len };
    if (s.len == 0) return out;
    out.ptr = (uint8_t*)malloc((size_t)s.len);
    if (out.ptr) memcpy(out.ptr, s.ptr, (size_t)s.len);
    else out.len = 0;
    return out;
}

/* A blob copied out through the caller's alloc, 0 when it refused */
static int mem_blob_out(const GeasStoreAlloc* alloc, GeasString s, GeasString* out) {
    out->ptr = NULL;
    out->len = s.len;
    if (s.len == 0) return 1;
    out->ptr = alloc->bytes(alloc->ctx, s.len);
    if (!out->ptr) return 0;
    memcpy(out->ptr, s.ptr, (size_t)s.len);
    return 1;
}

static GeasValue mem_value_dup(const GeasValue* v) {
    GeasValue out = *v;
    if (v->ty == GEAS_TY_STRING) out.as.s = mem_blob_dup(v->as.s);
    return out;
}

static int mem_value_eq(const GeasValue* a, const GeasValue* b) {
    if (a->ty != b->ty) return 0;
    switch (a->ty) {
    case GEAS_TY_STRING:
        return a->as.s.len == b->as.s.len &&
               (a->as.s.len == 0 || memcmp(a->as.s.ptr, b->as.s.ptr, (size_t)a->as.s.len) == 0);
    case GEAS_TY_FLOAT:
        return a->as.f == b->as.f;
    case GEAS_TY_BOOL:
    case GEAS_TY_BYTE:
        return a->as.b == b->as.b;
    case GEAS_TY_CHAR:
        return a->as.ch == b->as.ch;
    default:
        return a->as.u == b->as.u;
    }
}

static int mem_is_scalar(uint32_t ty) {
    return ty == GEAS_TY_INT || ty == GEAS_TY_UINT || ty == GEAS_TY_FLOAT ||
           ty == GEAS_TY_BOOL || ty == GEAS_TY_BYTE || ty == GEAS_TY_CHAR ||
           ty == GEAS_TY_STRING;
}

static void mem_row_free(MemRow* r, uint32_t ncols) {
    if (!r->cols) return;
    for (uint32_t i = 0; i < ncols; i++) {
        if (r->cols[i].ty == GEAS_TY_STRING) free(r->cols[i].as.s.ptr);
    }
    free(r->cols);
    r->cols = NULL;
}

/* An owned copy of ncols values, NULL when out of memory */
static GeasValue* mem_cols_dup(const GeasValue* cols, uint32_t ncols) {
    GeasValue* out = (GeasValue*)calloc(ncols, sizeof(GeasValue));
    if (!out) return NULL;
    for (uint32_t i = 0; i < ncols; i++) out[i] = mem_value_dup(&cols[i]);
    return out;
}

/* ---- tables ---- */

static void mem_table_free(MemTable* t) {
    for (size_t i = 0; i < t->nrows; i++) mem_row_free(&t->rows[i], t->ncols);
    for (uint32_t i = 0; i < t->ncols; i++) free(t->col_names[i]);
    free(t->rows);
    free(t->col_names);
    free(t->col_types);
    free(t->name);
}

static void mem_tables_free(MemTables* ts) {
    for (size_t i = 0; i < ts->ntables; i++) mem_table_free(&ts->tables[i]);
    free(ts->tables);
    ts->tables = NULL;
    ts->ntables = 0;
}

/* A deep copy of one table, 0 when out of memory */
static int mem_table_dup(const MemTable* t, MemTable* out) {
    memset(out, 0, sizeof(*out));
    out->name = strdup(t->name);
    out->ncols = t->ncols;
    out->col_names = (char**)calloc(t->ncols, sizeof(char*));
    out->col_types = (uint32_t*)calloc(t->ncols, sizeof(uint32_t));
    out->rows = (MemRow*)calloc(t->nrows ? t->nrows : 1, sizeof(MemRow));
    if (!out->name || !out->col_names || !out->col_types || !out->rows) return 0;
    for (uint32_t i = 0; i < t->ncols; i++) {
        out->col_names[i] = strdup(t->col_names[i]);
        out->col_types[i] = t->col_types[i];
    }
    for (size_t i = 0; i < t->nrows; i++) {
        out->rows[i].cols = mem_cols_dup(t->rows[i].cols, t->ncols);
        out->nrows++;
        if (!out->rows[i].cols) return 0;
    }
    return 1;
}

/* A deep copy of every table, the snapshot a transaction keeps */
static int mem_tables_dup(const MemTables* ts, MemTables* out) {
    out->tables = (MemTable*)calloc(ts->ntables ? ts->ntables : 1, sizeof(MemTable));
    out->ntables = 0;
    if (!out->tables) return 0;
    for (size_t i = 0; i < ts->ntables; i++) {
        int is_ok = mem_table_dup(&ts->tables[i], &out->tables[i]);
        out->ntables++;
        if (!is_ok) return 0;
    }
    return 1;
}

static MemTable* mem_table_find(MemDb* db, const char* name) {
    for (size_t i = 0; i < db->data.ntables; i++) {
        if (strcmp(db->data.tables[i].name, name) == 0) return &db->data.tables[i];
    }
    return NULL;
}

/* The row whose first column equals key, or -1 */
static long mem_row_index(const MemTable* t, const GeasValue* key) {
    for (size_t i = 0; i < t->nrows; i++) {
        if (mem_value_eq(&t->rows[i].cols[0], key)) return (long)i;
    }
    return -1;
}

/* ---- the connection ---- */

static GeasStatus mem_fail(MemConn* c, GeasStatus st, const char* why) {
    snprintf(c->error, sizeof(c->error), "%s", why);
    return st;
}

static MemDb* mem_db_new(const char* name) {
    MemDb* db = (MemDb*)calloc(1, sizeof(MemDb));
    if (!db) return NULL;
    db->name = strdup(name);
    db->gen_state = 0x9e3779b97f4a7c15ULL ^ (uint64_t)(uintptr_t)db;
    if (!db->name || pthread_mutex_init(&db->mu, NULL) != 0) {
        free(db->name);
        free(db);
        return NULL;
    }
    return db;
}

static GeasStatus mem_open(void* user, const char* target, void** conn_out) {
    MemStore* store = (MemStore*)user;
    if (!store || !target || !*target) return GEAS_ERR_STORE;
    MemConn* c = (MemConn*)calloc(1, sizeof(MemConn));
    if (!c) return GEAS_ERR_OOM;
    pthread_mutex_lock(&store->mu);
    MemDb* db = store->dbs;
    while (db && strcmp(db->name, target) != 0) db = db->next;
    if (!db && (db = mem_db_new(target)) != NULL) {
        db->next = store->dbs;
        store->dbs = db;
    }
    pthread_mutex_unlock(&store->mu);
    if (!db) {
        free(c);
        return GEAS_ERR_OOM;
    }
    c->db = db;
    *conn_out = c;
    return GEAS_OK;
}

/* A transaction still open at close rolls back, the seam's close rule */
static void mem_close(void* conn) {
    MemConn* c = (MemConn*)conn;
    if (!c) return;
    if (c->is_in_txn) {
        pthread_mutex_lock(&c->db->mu);
        mem_tables_free(&c->db->data);
        c->db->data = c->snapshot;
        pthread_mutex_unlock(&c->db->mu);
    }
    free(c);
}

static const char* mem_error(void* conn) {
    MemConn* c = (MemConn*)conn;
    return c && c->error[0] ? c->error : NULL;
}

/* ---- the park rows ---- */

/* A fresh odd generation, never the one before it */
static int64_t mem_next_gen(MemDb* db) {
    uint64_t x = db->gen_state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    db->gen_state = x;
    return (int64_t)(x | 1);
}

static void mem_park_free(MemPark* p) {
    GeasString* blobs[] = { &p->row.key, &p->row.contract, &p->row.vows, &p->row.latches,
                            &p->row.errs, &p->row.subtxn, &p->row.flow };
    for (size_t i = 0; i < sizeof(blobs) / sizeof(blobs[0]); i++) free(blobs[i]->ptr);
}

static int mem_blob_eq(GeasString a, GeasString b) {
    return a.len == b.len && (a.len == 0 || memcmp(a.ptr, b.ptr, (size_t)a.len) == 0);
}

static long mem_park_index(MemDb* db, GeasString key) {
    for (size_t i = 0; i < db->nparks; i++) {
        if (mem_blob_eq(db->parks[i].row.key, key)) return (long)i;
    }
    return -1;
}

static GeasStoreParkRow mem_park_dup(const GeasStoreParkRow* r) {
    GeasStoreParkRow out = *r;
    out.key = mem_blob_dup(r->key);
    out.contract = mem_blob_dup(r->contract);
    out.vows = mem_blob_dup(r->vows);
    out.latches = mem_blob_dup(r->latches);
    out.errs = mem_blob_dup(r->errs);
    out.subtxn = mem_blob_dup(r->subtxn);
    out.flow = mem_blob_dup(r->flow);
    return out;
}

static GeasStatus mem_park_put(void* conn, const GeasStoreParkRow* row) {
    MemDb* db = ((MemConn*)conn)->db;
    pthread_mutex_lock(&db->mu);
    long at = mem_park_index(db, row->key);
    GeasStatus st = GEAS_OK;
    if (at < 0) {
        MemPark* grown = (MemPark*)realloc(db->parks, (db->nparks + 1) * sizeof(MemPark));
        if (grown) {
            db->parks = grown;
            at = (long)db->nparks++;
        } else {
            st = GEAS_ERR_OOM;
        }
    } else {
        mem_park_free(&db->parks[at]);
    }
    if (st == GEAS_OK) {
        db->parks[at].row = mem_park_dup(row);
        db->parks[at].row.gen = mem_next_gen(db);
    }
    pthread_mutex_unlock(&db->mu);
    return st;
}

static GeasStatus mem_park_get(void* conn, const GeasString* key, const GeasStoreAlloc* alloc,
                               GeasStoreParkRow* out, int* is_found) {
    MemDb* db = ((MemConn*)conn)->db;
    pthread_mutex_lock(&db->mu);
    long at = mem_park_index(db, *key);
    GeasStatus st = GEAS_OK;
    if (at >= 0) {
        const GeasStoreParkRow* r = &db->parks[at].row;
        *out = *r;
        out->key = *key;
        int is_ok = mem_blob_out(alloc, r->contract, &out->contract) &&
                    mem_blob_out(alloc, r->vows, &out->vows) &&
                    mem_blob_out(alloc, r->latches, &out->latches) &&
                    mem_blob_out(alloc, r->errs, &out->errs) &&
                    mem_blob_out(alloc, r->subtxn, &out->subtxn) &&
                    mem_blob_out(alloc, r->flow, &out->flow);
        st = is_ok ? GEAS_OK : GEAS_ERR_OOM;
        *is_found = is_ok;
    }
    pthread_mutex_unlock(&db->mu);
    return st;
}

static int mem_park_same(const GeasStoreParkRow* a, const GeasStoreParkRow* b) {
    return mem_blob_eq(a->contract, b->contract) && a->version == b->version &&
           a->shape_hash == b->shape_hash && a->state == b->state &&
           a->signed_at == b->signed_at && mem_blob_eq(a->vows, b->vows) &&
           mem_blob_eq(a->latches, b->latches) && mem_blob_eq(a->errs, b->errs) &&
           mem_blob_eq(a->subtxn, b->subtxn) && mem_blob_eq(a->flow, b->flow) &&
           a->gen == b->gen;
}

/* The compare and delete, one step under the database's lock */
static GeasStatus mem_park_take(void* conn, const GeasStoreParkRow* expected, int* is_taken) {
    MemDb* db = ((MemConn*)conn)->db;
    pthread_mutex_lock(&db->mu);
    long at = mem_park_index(db, expected->key);
    if (at >= 0 && mem_park_same(&db->parks[at].row, expected)) {
        mem_park_free(&db->parks[at]);
        db->parks[at] = db->parks[db->nparks - 1];
        db->nparks--;
        *is_taken = 1;
    }
    pthread_mutex_unlock(&db->mu);
    return GEAS_OK;
}

/* ---- the transactions ---- */

static GeasStatus mem_begin(void* conn) {
    MemConn* c = (MemConn*)conn;
    if (c->is_in_txn) return mem_fail(c, GEAS_ERR_STORE, "a transaction is already open");
    pthread_mutex_lock(&c->db->mu);
    int is_ok = mem_tables_dup(&c->db->data, &c->snapshot);
    pthread_mutex_unlock(&c->db->mu);
    if (!is_ok) {
        mem_tables_free(&c->snapshot);
        return GEAS_ERR_OOM;
    }
    c->is_in_txn = 1;
    return GEAS_OK;
}

static GeasStatus mem_commit(void* conn) {
    MemConn* c = (MemConn*)conn;
    if (!c->is_in_txn) return mem_fail(c, GEAS_ERR_STORE, "no transaction is open");
    mem_tables_free(&c->snapshot);
    c->is_in_txn = 0;
    return GEAS_OK;
}

static GeasStatus mem_rollback(void* conn) {
    MemConn* c = (MemConn*)conn;
    if (!c->is_in_txn) return mem_fail(c, GEAS_ERR_STORE, "no transaction is open");
    pthread_mutex_lock(&c->db->mu);
    mem_tables_free(&c->db->data);
    c->db->data = c->snapshot;
    pthread_mutex_unlock(&c->db->mu);
    memset(&c->snapshot, 0, sizeof(c->snapshot));
    c->is_in_txn = 0;
    return GEAS_OK;
}

/* ---- the keyed rows ---- */

/* Whether a present table has the schema's columns, name and type in order */
static int mem_table_matches(const MemTable* t, const GeasSchemaDesc* schema) {
    if (t->ncols != schema->ncols) return 0;
    for (uint32_t i = 0; i < t->ncols; i++) {
        if (strcmp(t->col_names[i], schema->cols[i].name) != 0) return 0;
        if (t->col_types[i] != schema->cols[i].ty) return 0;
    }
    return 1;
}

static GeasStatus mem_table_add(MemDb* db, const GeasSchemaDesc* schema) {
    MemTable* grown = (MemTable*)realloc(db->data.tables,
                                         (db->data.ntables + 1) * sizeof(MemTable));
    if (!grown) return GEAS_ERR_OOM;
    db->data.tables = grown;
    MemTable* t = &grown[db->data.ntables];
    memset(t, 0, sizeof(*t));
    t->name = strdup(schema->table);
    t->ncols = schema->ncols;
    t->col_names = (char**)calloc(schema->ncols, sizeof(char*));
    t->col_types = (uint32_t*)calloc(schema->ncols, sizeof(uint32_t));
    if (!t->name || !t->col_names || !t->col_types) {
        mem_table_free(t);
        return GEAS_ERR_OOM;
    }
    for (uint32_t i = 0; i < schema->ncols; i++) {
        t->col_names[i] = strdup(schema->cols[i].name);
        t->col_types[i] = schema->cols[i].ty;
    }
    db->data.ntables++;
    return GEAS_OK;
}

static GeasStatus mem_reconcile(void* conn, const GeasSchemaDesc* schema) {
    MemConn* c = (MemConn*)conn;
    if (!schema || !schema->table) return GEAS_ERR_STORE;
    if (schema->ncols == 0) return GEAS_ERR_TYPE;
    for (uint32_t i = 0; i < schema->ncols; i++) {
        if (!mem_is_scalar(schema->cols[i].ty)) return GEAS_ERR_TYPE;
    }
    pthread_mutex_lock(&c->db->mu);
    MemTable* t = mem_table_find(c->db, schema->table);
    GeasStatus st = t ? (mem_table_matches(t, schema) ? GEAS_OK : GEAS_ERR_TYPE)
                      : mem_table_add(c->db, schema);
    pthread_mutex_unlock(&c->db->mu);
    return st;
}

/* One row copied out as a record through alloc */
static GeasStatus mem_row_out(const MemTable* t, const MemRow* r, const GeasStoreAlloc* alloc,
                              GeasValue* out) {
    GeasValue* fields = (GeasValue*)alloc->bytes(alloc->ctx, t->ncols * sizeof(GeasValue));
    if (!fields) return GEAS_ERR_OOM;
    for (uint32_t i = 0; i < t->ncols; i++) {
        fields[i] = r->cols[i];
        if (r->cols[i].ty != GEAS_TY_STRING) continue;
        if (!mem_blob_out(alloc, r->cols[i].as.s, &fields[i].as.s)) return GEAS_ERR_OOM;
    }
    memset(out, 0, sizeof(*out));
    out->ty = GEAS_TY_RECORD;
    out->as.list.data = fields;
    out->as.list.len = t->ncols;
    out->as.list.cap = t->ncols;
    return GEAS_OK;
}

static GeasStatus mem_row_find(void* conn, const GeasSchemaDesc* schema, const GeasValue* key,
                               const GeasStoreAlloc* alloc, GeasValue* row_out, int* is_found) {
    MemConn* c = (MemConn*)conn;
    pthread_mutex_lock(&c->db->mu);
    MemTable* t = mem_table_find(c->db, schema->table);
    GeasStatus st = t ? GEAS_OK : mem_fail(c, GEAS_ERR_STORE, "no such table");
    long at = t ? mem_row_index(t, key) : -1;
    if (at >= 0) {
        st = mem_row_out(t, &t->rows[at], alloc, row_out);
        *is_found = st == GEAS_OK;
    }
    pthread_mutex_unlock(&c->db->mu);
    return st;
}

/* Whether ncols values fit the table's column types */
static int mem_cols_fit(const MemTable* t, const GeasValue* cols) {
    for (uint32_t i = 0; i < t->ncols; i++) {
        if (cols[i].ty != t->col_types[i]) return 0;
    }
    return 1;
}

static GeasStatus mem_row_insert(void* conn, const GeasSchemaDesc* schema, const GeasValue* cols) {
    MemConn* c = (MemConn*)conn;
    pthread_mutex_lock(&c->db->mu);
    MemTable* t = mem_table_find(c->db, schema->table);
    GeasStatus st = GEAS_OK;
    if (!t || !mem_cols_fit(t, cols)) st = mem_fail(c, GEAS_ERR_STORE, "no such table");
    else if (mem_row_index(t, &cols[0]) >= 0) st = mem_fail(c, GEAS_ERR_STORE, "key taken");
    MemRow* grown = st == GEAS_OK ? (MemRow*)realloc(t->rows, (t->nrows + 1) * sizeof(MemRow))
                                  : NULL;
    if (st == GEAS_OK && grown) t->rows = grown;
    GeasValue* copy = grown ? mem_cols_dup(cols, t->ncols) : NULL;
    if (st == GEAS_OK && !copy) st = GEAS_ERR_OOM;
    if (st == GEAS_OK) t->rows[t->nrows++].cols = copy;
    pthread_mutex_unlock(&c->db->mu);
    return st;
}

static GeasStatus mem_row_update(void* conn, const GeasSchemaDesc* schema, const GeasValue* key,
                                 const GeasValue* cols) {
    MemConn* c = (MemConn*)conn;
    pthread_mutex_lock(&c->db->mu);
    MemTable* t = mem_table_find(c->db, schema->table);
    GeasStatus st = t && mem_cols_fit(t, cols) ? GEAS_OK
                                               : mem_fail(c, GEAS_ERR_STORE, "no such table");
    long at = st == GEAS_OK ? mem_row_index(t, key) : -1;
    GeasValue* copy = at >= 0 ? mem_cols_dup(cols, t->ncols) : NULL;
    if (at >= 0 && !copy) st = GEAS_ERR_OOM;
    if (copy) {
        mem_row_free(&t->rows[at], t->ncols);
        t->rows[at].cols = copy;
    }
    pthread_mutex_unlock(&c->db->mu);
    return st;
}

static GeasStatus mem_row_delete(void* conn, const GeasSchemaDesc* schema, const GeasValue* key) {
    MemConn* c = (MemConn*)conn;
    pthread_mutex_lock(&c->db->mu);
    MemTable* t = mem_table_find(c->db, schema->table);
    GeasStatus st = t ? GEAS_OK : mem_fail(c, GEAS_ERR_STORE, "no such table");
    long at = t ? mem_row_index(t, key) : -1;
    if (at >= 0) {
        mem_row_free(&t->rows[at], t->ncols);
        t->rows[at] = t->rows[t->nrows - 1];
        t->nrows--;
    }
    pthread_mutex_unlock(&c->db->mu);
    return st;
}

/* ---- the table and the store ---- */

static const GeasStoreBackend MEMORY_BACKEND = {
    .size = (uint32_t)sizeof(GeasStoreBackend),
    .open = mem_open,
    .close = mem_close,
    .park_put = mem_park_put,
    .park_get = mem_park_get,
    .park_take = mem_park_take,
    .begin = mem_begin,
    .commit = mem_commit,
    .rollback = mem_rollback,
    .reconcile = mem_reconcile,
    .row_find = mem_row_find,
    .row_insert = mem_row_insert,
    .row_update = mem_row_update,
    .row_delete = mem_row_delete,
    .error = mem_error,
};

__attribute__((unused)) static void mem_store_init(MemStore* store) {
    memset(store, 0, sizeof(*store));
    pthread_mutex_init(&store->mu, NULL);
}

/* Frees every database, once no runtime holds a connection to it */
__attribute__((unused)) static void mem_store_free(MemStore* store) {
    MemDb* db = store->dbs;
    while (db) {
        MemDb* next = db->next;
        for (size_t i = 0; i < db->nparks; i++) mem_park_free(&db->parks[i]);
        free(db->parks);
        mem_tables_free(&db->data);
        pthread_mutex_destroy(&db->mu);
        free(db->name);
        free(db);
        db = next;
    }
    store->dbs = NULL;
    pthread_mutex_destroy(&store->mu);
}

/* How many park rows the named database holds */
__attribute__((unused)) static size_t mem_store_parks(MemStore* store, const char* name) {
    size_t n = 0;
    pthread_mutex_lock(&store->mu);
    for (MemDb* db = store->dbs; db; db = db->next) {
        if (strcmp(db->name, name) != 0) continue;
        pthread_mutex_lock(&db->mu);
        n = db->nparks;
        pthread_mutex_unlock(&db->mu);
    }
    pthread_mutex_unlock(&store->mu);
    return n;
}

#endif /* GEAS_TEST_STORE_MEMORY_H */
