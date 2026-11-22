/* storesqlite.c: the built in backend's keyed row and park row entries, and
 * the GeasStoreBackend table that puts SQLite behind the seam like any other
 * backend. Every entry here is SQL run through the core in store.c, and the
 * text of each statement is the text the runtime has always run: the same
 * SELECT, INSERT, UPDATE, and DELETE a Store call builds from its schema,
 * and the same park table DDL, INSERT OR REPLACE, SELECT, and claim DELETE,
 * so a file the built in backend writes is the file it always wrote, byte
 * for byte, and an older row reads back as it always did. */

#include "store_internal.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* ---- the keyed rows ---- */

/* The byte budget a column name list needs, so no fixed cap can clip a
 * wide schema */
static size_t cols_span(const GeasSchemaDesc* s) {
    size_t n = 0;
    for (uint32_t i = 0; i < s->ncols; i++) n += strlen(s->cols[i].name) + 4;
    return n;
}

/* SELECT c0, c1, ... FROM table WHERE pk=?, the one row lookup by key */
static char* sql_select(const GeasSchemaDesc* s) {
    size_t need = 48 + strlen(s->table) + strlen(s->cols[0].name) + cols_span(s);
    char* q = (char*)malloc(need);
    if (!q) return NULL;
    size_t n = 0;
    n += (size_t)snprintf(q + n, need - n, "SELECT ");
    for (uint32_t i = 0; i < s->ncols; i++)
        n += (size_t)snprintf(q + n, need - n, "%s%s", i ? ", " : "", s->cols[i].name);
    snprintf(q + n, need - n, " FROM %s WHERE %s=?", s->table, s->cols[0].name);
    return q;
}

/* INSERT INTO table(c0, ...) VALUES(?, ...), every column bound in order */
static char* sql_insert(const GeasSchemaDesc* s) {
    size_t need = 48 + strlen(s->table) + cols_span(s) + (size_t)s->ncols * 3;
    char* q = (char*)malloc(need);
    if (!q) return NULL;
    size_t n = 0;
    n += (size_t)snprintf(q + n, need - n, "INSERT INTO %s(", s->table);
    for (uint32_t i = 0; i < s->ncols; i++)
        n += (size_t)snprintf(q + n, need - n, "%s%s", i ? ", " : "", s->cols[i].name);
    n += (size_t)snprintf(q + n, need - n, ") VALUES(");
    for (uint32_t i = 0; i < s->ncols; i++)
        n += (size_t)snprintf(q + n, need - n, "%s?", i ? ", " : "");
    snprintf(q + n, need - n, ")");
    return q;
}

/* UPDATE table SET c0=?, c1=?, ... WHERE pk=?, the row's columns then the key */
static char* sql_update(const GeasSchemaDesc* s) {
    size_t need = 48 + strlen(s->table) + strlen(s->cols[0].name) + cols_span(s) * 2;
    char* q = (char*)malloc(need);
    if (!q) return NULL;
    size_t n = 0;
    n += (size_t)snprintf(q + n, need - n, "UPDATE %s SET ", s->table);
    for (uint32_t i = 0; i < s->ncols; i++)
        n += (size_t)snprintf(q + n, need - n, "%s%s=?", i ? ", " : "", s->cols[i].name);
    snprintf(q + n, need - n, " WHERE %s=?", s->cols[0].name);
    return q;
}

/* DELETE FROM table WHERE pk=? */
static char* sql_delete(const GeasSchemaDesc* s) {
    size_t need = 48 + strlen(s->table) + strlen(s->cols[0].name);
    char* q = (char*)malloc(need);
    if (!q) return NULL;
    snprintf(q, need, "DELETE FROM %s WHERE %s=?", s->table, s->cols[0].name);
    return q;
}

static GeasStatus sqlite_row_find(void* conn, const GeasSchemaDesc* schema,
                                  const GeasValue* key, const GeasStoreAlloc* alloc,
                                  GeasValue* row_out, int* is_found) {
    *is_found = 0;
    char* sql = sql_select(schema);
    uint32_t* cts = (uint32_t*)malloc((size_t)schema->ncols * sizeof(uint32_t));
    GeasStatus st = GEAS_ERR_OOM;
    if (sql && cts) {
        for (uint32_t i = 0; i < schema->ncols; i++) cts[i] = schema->cols[i].ty;
        GeasValue rows;
        st = geas_sqlite_query(conn, sql, key, 1, cts, schema->ncols, alloc, &rows);
        if (st == GEAS_OK && rows.as.list.len > 0) {
            *row_out = ((GeasValue*)rows.as.list.data)[0];
            *is_found = 1;
        }
    }
    free(sql);
    free(cts);
    return st;
}

static GeasStatus sqlite_row_insert(void* conn, const GeasSchemaDesc* schema,
                                    const GeasValue* cols) {
    char* sql = sql_insert(schema);
    if (!sql) return GEAS_ERR_OOM;
    GeasStatus st = geas_sqlite_exec_params(conn, sql, cols, schema->ncols, NULL);
    free(sql);
    return st;
}

static GeasStatus sqlite_row_update(void* conn, const GeasSchemaDesc* schema,
                                    const GeasValue* key, const GeasValue* cols) {
    char* sql = sql_update(schema);
    GeasValue* params = (GeasValue*)malloc((size_t)(schema->ncols + 1) * sizeof(GeasValue));
    GeasStatus st = GEAS_ERR_OOM;
    if (sql && params) {
        memcpy(params, cols, (size_t)schema->ncols * sizeof(GeasValue));
        params[schema->ncols] = *key;
        st = geas_sqlite_exec_params(conn, sql, params, (size_t)schema->ncols + 1, NULL);
    }
    free(sql);
    free(params);
    return st;
}

static GeasStatus sqlite_row_delete(void* conn, const GeasSchemaDesc* schema,
                                    const GeasValue* key) {
    char* sql = sql_delete(schema);
    if (!sql) return GEAS_ERR_OOM;
    GeasStatus st = geas_sqlite_exec_params(conn, sql, key, 1, NULL);
    free(sql);
    return st;
}

/* ---- the park table ---- */

/* The malloc arena the column probe reads its one row into, freed whole */
typedef struct ProbeChunk {
    struct ProbeChunk* next;
} ProbeChunk;

static uint8_t* probe_bytes(void* ctx, uint64_t n) {
    ProbeChunk** head = (ProbeChunk**)ctx;
    ProbeChunk* ch = malloc(sizeof(ProbeChunk) + (size_t)n);
    if (!ch) return NULL;
    ch->next = *head;
    *head = ch;
    return (uint8_t*)(ch + 1);
}

static void probe_free(ProbeChunk* head) {
    while (head) {
        ProbeChunk* next = head->next;
        free(head);
        head = next;
    }
}

/* The park row's schema, one table the runtime owns in whatever database the
 * caller names. The blobs are the wire codec's canonical encoding, the same
 * bytes the network trusts, so a parked value round trips exactly and the
 * codec's goldens stand guard over the park format for free. */
static const char* PARK_DDL =
    "CREATE TABLE IF NOT EXISTS geas_park ("
    "pkey TEXT PRIMARY KEY, contract TEXT, version INTEGER, "
    "shape_hash INTEGER, state INTEGER, signed_at INTEGER, "
    "vows BLOB, latches BLOB, errs BLOB, subtxn BLOB, flow BLOB, gen INTEGER)";

/* Whether the park table has a column, the count query naming it read from
 * the table's schema */
static GeasStatus park_has_column(void* conn, const char* count_sql, int* has) {
    *has = 0;
    ProbeChunk* arena = NULL;
    GeasStoreAlloc alloc = { probe_bytes, &arena };
    static const uint32_t cols[1] = { GEAS_TY_INT };
    GeasValue rows;
    memset(&rows, 0, sizeof(rows));
    GeasStatus st = geas_sqlite_query(conn, count_sql, NULL, 0, cols, 1, &alloc, &rows);
    if (st == GEAS_OK && rows.as.list.len == 1) {
        const GeasValue* row = (const GeasValue*)rows.as.list.data;
        *has = ((const GeasValue*)row[0].as.list.data)[0].as.i > 0;
    }
    probe_free(arena);
    return st;
}

/* Adds a column the table lacks, looked for first so the ALTER is never
 * fired blind. Another connection, in this process or another, may add the
 * same column between the look and the ALTER, so an ALTER that fails is
 * followed by a second look: the column there now is success, and anything
 * else is the ALTER's own failure, never swallowed */
static GeasStatus park_add_column(void* conn, const char* count_sql, const char* alter) {
    int has = 0;
    GeasStatus st = park_has_column(conn, count_sql, &has);
    if (st != GEAS_OK || has) return st;
    GeasStatus altered = geas_sqlite_exec(conn, alter);
    if (altered == GEAS_OK) return GEAS_OK;
    st = park_has_column(conn, count_sql, &has);
    if (st == GEAS_OK && has) return GEAS_OK;
    return altered;
}

/* The row format grows by tail columns, and a table made by an earlier
 * format is brought forward in place with one ADD COLUMN per column it
 * lacks, its rows kept as they are.
 *
 * flow is the workflow state, one versioned blob flowpark.c writes and
 * reads. A row from before it reads an empty blob, the spelling flowpark.c
 * takes for "a row from before the workflow state".
 *
 * gen is the write's generation, a fresh nonzero random number every park
 * writes, which a claim's delete matches beside the row's content. A row
 * claimed and parked again with the same bytes is a different write, so a
 * claimer that read the earlier one takes nothing. A row from before the
 * column reads generation 0 and is claimed by its content alone, as it
 * always was */
static GeasStatus park_ensure_table(void* conn) {
    GeasStatus st = geas_sqlite_exec(conn, PARK_DDL);
    if (st == GEAS_OK) {
        st = park_add_column(conn,
            "SELECT COUNT(*) FROM pragma_table_info('geas_park') WHERE name = 'flow'",
            "ALTER TABLE geas_park ADD COLUMN flow BLOB");
    }
    if (st == GEAS_OK) {
        st = park_add_column(conn,
            "SELECT COUNT(*) FROM pragma_table_info('geas_park') WHERE name = 'gen'",
            "ALTER TABLE geas_park ADD COLUMN gen INTEGER");
    }
    return st;
}

static GeasValue blob_param(const GeasString* s) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_STRING;
    v.as.s = *s;
    return v;
}

static GeasValue int_param(int64_t i) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_INT;
    v.as.i = i;
    return v;
}

/* The row's columns from the key through the flow, the frame the write and
 * the claim bind in table order */
static void park_params(const GeasStoreParkRow* row, GeasValue params[11]) {
    params[0] = blob_param(&row->key);
    params[1] = blob_param(&row->contract);
    params[2] = int_param(row->version);
    params[3] = int_param((int64_t)row->shape_hash);
    params[4] = int_param(row->state);
    params[5] = int_param(row->signed_at);
    params[6] = blob_param(&row->vows);
    params[7] = blob_param(&row->latches);
    params[8] = blob_param(&row->errs);
    params[9] = blob_param(&row->subtxn);
    params[10] = blob_param(&row->flow);
}

/* The write: the table brought forward, then one INSERT OR REPLACE whose
 * generation SQLite draws itself */
static GeasStatus sqlite_park_put(void* conn, const GeasStoreParkRow* row) {
    GeasStatus st = park_ensure_table(conn);
    if (st != GEAS_OK) return st;
    GeasValue params[11];
    park_params(row, params);
    return geas_sqlite_exec_params(conn,
        "INSERT OR REPLACE INTO geas_park (pkey, contract, version, "
        "shape_hash, state, signed_at, vows, latches, errs, subtxn, flow, gen) "
        "VALUES (?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,random() | 1)",
        params, 11, NULL);
}

/* The read: every column of the row under key, a row from before the
 * generation column reading generation 0 */
static GeasStatus sqlite_park_get(void* conn, const GeasString* key, const GeasStoreAlloc* alloc,
                                  GeasStoreParkRow* out, int* is_found) {
    *is_found = 0;
    GeasStatus st = park_ensure_table(conn);
    if (st != GEAS_OK) return st;
    static const uint32_t cols[11] = {
        GEAS_TY_STRING, GEAS_TY_INT, GEAS_TY_UINT, GEAS_TY_INT, GEAS_TY_INT,
        GEAS_TY_STRING, GEAS_TY_STRING, GEAS_TY_STRING, GEAS_TY_STRING,
        GEAS_TY_STRING, GEAS_TY_INT
    };
    GeasValue kv = blob_param(key);
    GeasValue rows;
    memset(&rows, 0, sizeof(rows));
    st = geas_sqlite_query(conn,
        "SELECT contract, version, shape_hash, state, signed_at, "
        "vows, latches, errs, subtxn, flow, coalesce(gen, 0) "
        "FROM geas_park WHERE pkey = ?1",
        &kv, 1, cols, 11, alloc, &rows);
    if (st != GEAS_OK || rows.as.list.len == 0) return st;
    const GeasValue* f = (const GeasValue*)((const GeasValue*)rows.as.list.data)[0].as.list.data;
    *out = (GeasStoreParkRow){
        .key = *key, .contract = f[0].as.s, .version = f[1].as.i,
        .shape_hash = f[2].as.u, .state = f[3].as.i, .signed_at = f[4].as.i,
        .vows = f[5].as.s, .latches = f[6].as.s, .errs = f[7].as.s,
        .subtxn = f[8].as.s, .flow = f[9].as.s, .gen = f[10].as.i,
    };
    *is_found = 1;
    return GEAS_OK;
}

/* The claim's take: one DELETE matching every column and the generation, a
 * transaction of its own. A column the reader saw as an empty blob may be
 * NULL in an old row, so the blobs compare through coalesce, and a row from
 * before the generation column reads generation 0 on both sides */
static GeasStatus sqlite_park_take(void* conn, const GeasStoreParkRow* expected, int* is_taken) {
    *is_taken = 0;
    GeasValue params[12];
    park_params(expected, params);
    params[11] = int_param(expected->gen);
    uint64_t affected = 0;
    GeasStatus st = geas_sqlite_exec_params(conn,
        "DELETE FROM geas_park WHERE pkey = ?1 AND contract = ?2 AND version = ?3 "
        "AND shape_hash = ?4 AND state = ?5 AND signed_at = ?6 "
        "AND coalesce(vows, x'') = ?7 AND coalesce(latches, x'') = ?8 "
        "AND coalesce(errs, x'') = ?9 AND coalesce(subtxn, x'') = ?10 "
        "AND coalesce(flow, x'') = ?11 AND coalesce(gen, 0) = ?12",
        params, 12, &affected);
    if (st == GEAS_OK) *is_taken = affected == 1;
    return st;
}

/* ---- the table ---- */

static const GeasStoreBackend SQLITE_BACKEND = {
    .size = (uint32_t)sizeof(GeasStoreBackend),
    .open = geas_sqlite_open,
    .close = geas_sqlite_close,
    .park_put = sqlite_park_put,
    .park_get = sqlite_park_get,
    .park_take = sqlite_park_take,
    .begin = geas_sqlite_begin,
    .commit = geas_sqlite_commit,
    .rollback = geas_sqlite_rollback,
    .reconcile = geas_sqlite_reconcile,
    .row_find = sqlite_row_find,
    .row_insert = sqlite_row_insert,
    .row_update = sqlite_row_update,
    .row_delete = sqlite_row_delete,
    .exec = geas_sqlite_exec,
    .exec_params = geas_sqlite_exec_params,
    .query = geas_sqlite_query,
    .error = geas_sqlite_error,
    .native = geas_sqlite_native,
};

const GeasStoreBackend* geas_store_sqlite_backend(void) {
    return &SQLITE_BACKEND;
}
