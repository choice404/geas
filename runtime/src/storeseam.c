/* storeseam.c: the store backend seam. Every geas_store_* call on a
 * connection lands here and dispatches through the GeasStoreBackend table
 * the connection was opened with, the built in SQLite one or one a host
 * registered under a scheme, so nothing above this unit knows which backend
 * holds its rows. The scheme table lives on the runtime: a registration
 * copies the backend's table in under the runtime lock while the runtime is
 * not frozen yet, and an open reads it under a leaf lock of its own, so an
 * open on any thread, an instance lock held or not, never waits on more
 * than the copy of one entry. */

#include "store_internal.h"
#include "runtime_internal.h"

#include <stdlib.h>
#include <string.h>

/* ---- scheme names ---- */

static int scheme_char_ok(char ch, int is_first) {
    if (ch >= 'a' && ch <= 'z') return 1;
    if (is_first) return 0;
    return (ch >= '0' && ch <= '9') || ch == '+' || ch == '-' || ch == '.';
}

/* The length of the scheme that leads text up to stop, 0 when the text is
 * not a scheme name */
static size_t scheme_span(const char* text, char stop) {
    size_t n = 0;
    while (text[n] && text[n] != stop) {
        if (n >= GEAS_STORE_SCHEME_MAX || !scheme_char_ok(text[n], n == 0)) return 0;
        n++;
    }
    return text[n] == stop ? n : 0;
}

/* The names the built in backend keeps, which no registration takes */
static int scheme_reserved(const char* name, size_t len) {
    return (len == 6 && memcmp(name, "sqlite", 6) == 0) ||
           (len == 4 && memcmp(name, "file", 4) == 0);
}

/* What the built in backend opens for dsn: the text past a "sqlite:"
 * prefix, or the dsn whole */
static const char* sqlite_target(const char* dsn) {
    if (strncmp(dsn, "sqlite:", 7) == 0) return dsn + 7;
    return dsn;
}

/* ---- opening and closing ---- */

/* The backend's table as the runtime keeps it: the bytes it filled in, zero
 * past them, so an entry a shorter table never had reads as absent */
static GeasStoreBackend backend_copy(const GeasStoreBackend* backend) {
    GeasStoreBackend copy;
    memset(&copy, 0, sizeof(copy));
    size_t n = backend->size < sizeof(copy) ? backend->size : sizeof(copy);
    memcpy(&copy, backend, n);
    copy.size = (uint32_t)n;
    return copy;
}

static GeasStatus open_with(const GeasStoreBackend* backend, void* user, const char* target,
                            GeasStore** out) {
    GeasStore* s = (GeasStore*)calloc(1, sizeof(GeasStore));
    if (!s) return GEAS_ERR_OOM;
    s->backend = *backend;
    GeasStatus st = backend->open(user, target, &s->conn);
    if (st != GEAS_OK) {
        free(s);
        return st;
    }
    *out = s;
    return GEAS_OK;
}

GeasStatus geas_store_open(const char* dsn, GeasStore** out) {
    if (!out) return GEAS_ERR_TYPE;
    *out = NULL;
    if (!dsn) return GEAS_ERR_STORE;
    return open_with(geas_store_sqlite_backend(), NULL, sqlite_target(dsn), out);
}

/* Copies the entry registered under the scheme that leads dsn, 1 when there
 * is one */
static int scheme_find(GeasRuntime* rt, const char* dsn, size_t len, GeasStoreScheme* found) {
    int is_found = 0;
    pthread_mutex_lock(&rt->schemes_mu);
    for (size_t i = 0; i < rt->nschemes && !is_found; i++) {
        const GeasStoreScheme* e = &rt->schemes[i];
        if (strlen(e->name) != len || memcmp(e->name, dsn, len) != 0) continue;
        *found = *e;
        is_found = 1;
    }
    pthread_mutex_unlock(&rt->schemes_mu);
    return is_found;
}

GeasStatus geas_store_open_rt(GeasRuntime* rt, const char* dsn, GeasStore** out) {
    if (!out) return GEAS_ERR_TYPE;
    *out = NULL;
    if (!rt) return GEAS_ERR_TYPE;
    if (!dsn) return GEAS_ERR_STORE;
    size_t len = scheme_span(dsn, ':');
    GeasStoreScheme entry;
    if (len && scheme_find(rt, dsn, len, &entry)) {
        return open_with(&entry.backend, entry.user, dsn + len + 1, out);
    }
    return geas_store_open(dsn, out);
}

void geas_store_close(GeasStore* s) {
    if (!s) return;
    s->backend.close(s->conn);
    free(s);
}

/* ---- the scheme table ---- */

int geas_store_schemes_init(GeasRuntime* rt) {
    return pthread_mutex_init(&rt->schemes_mu, NULL) == 0;
}

void geas_store_schemes_free(GeasRuntime* rt) {
    free(rt->schemes);
    rt->schemes = NULL;
    rt->nschemes = 0;
    pthread_mutex_destroy(&rt->schemes_mu);
}

static int backend_complete(const GeasStoreBackend* b) {
    return b->open && b->close && b->park_put && b->park_get && b->park_take;
}

/* Adds the entry under the leaf lock, a name already there refused */
static GeasStatus scheme_add(GeasRuntime* rt, const GeasStoreScheme* entry) {
    GeasStatus st = GEAS_OK;
    pthread_mutex_lock(&rt->schemes_mu);
    for (size_t i = 0; i < rt->nschemes && st == GEAS_OK; i++) {
        if (strcmp(rt->schemes[i].name, entry->name) == 0) st = GEAS_ERR_NAME;
    }
    if (st == GEAS_OK) {
        void* base = rt->schemes;
        st = geas_rt_table_grow(&base, &rt->scheme_cap, rt->nschemes + 1, sizeof(GeasStoreScheme));
        rt->schemes = base;
    }
    if (st == GEAS_OK) rt->schemes[rt->nschemes++] = *entry;
    pthread_mutex_unlock(&rt->schemes_mu);
    return st;
}

GeasStatus geas_store_register_backend(GeasRuntime* rt, const char* scheme,
                                       const GeasStoreBackend* backend, void* user) {
    if (!rt || !scheme || !backend) return GEAS_ERR_TYPE;
    if (backend->size < GEAS_STORE_BACKEND_V1_SIZE) return GEAS_ERR_VERSION;
    GeasStoreScheme entry;
    memset(&entry, 0, sizeof(entry));
    entry.backend = backend_copy(backend);
    entry.user = user;
    if (!backend_complete(&entry.backend)) return GEAS_ERR_TYPE;
    size_t len = scheme_span(scheme, '\0');
    if (len == 0 || scheme_reserved(scheme, len)) return GEAS_ERR_NAME;
    memcpy(entry.name, scheme, len);
    /* The runtime lock orders the registration against the freeze */
    pthread_mutex_lock(&rt->lock);
    GeasStatus st = rt->frozen ? GEAS_ERR_STATE : scheme_add(rt, &entry);
    pthread_mutex_unlock(&rt->lock);
    return st;
}

/* ---- the SQL entries ---- */

GeasStatus geas_store_exec(GeasStore* s, const char* sql) {
    if (!s || !sql || !s->backend.exec) return GEAS_ERR_STORE;
    return s->backend.exec(s->conn, sql);
}

GeasStatus geas_store_exec_params(GeasStore* s, const char* sql,
                                  const GeasValue* params, size_t nparams,
                                  uint64_t* affected) {
    if (!s || !sql || !s->backend.exec_params) return GEAS_ERR_STORE;
    return s->backend.exec_params(s->conn, sql, params, nparams, affected);
}

GeasStatus geas_store_query(GeasStore* s, const char* sql,
                            const GeasValue* params, size_t nparams,
                            const uint32_t* col_types,
                            const GeasString* col_names, size_t ncols,
                            const GeasStoreAlloc* alloc, GeasValue* rows_out) {
    /* The positional record repr carries no names, so the array is the
     * caller's and never reaches the backend */
    (void)col_names;
    if (!rows_out) return GEAS_ERR_TYPE;
    memset(rows_out, 0, sizeof(*rows_out));
    if (!s || !sql || !s->backend.query) return GEAS_ERR_STORE;
    return s->backend.query(s->conn, sql, params, nparams, col_types, ncols, alloc, rows_out);
}

/* ---- schema and transactions ---- */

GeasStatus geas_store_reconcile(GeasStore* s, const GeasSchemaDesc* schema) {
    if (!s || !s->backend.reconcile) return GEAS_ERR_STORE;
    return s->backend.reconcile(s->conn, schema);
}

GeasStatus geas_store_begin(GeasStore* s) {
    if (!s || !s->backend.begin) return GEAS_ERR_STORE;
    return s->backend.begin(s->conn);
}

GeasStatus geas_store_commit(GeasStore* s) {
    if (!s || !s->backend.commit) return GEAS_ERR_STORE;
    return s->backend.commit(s->conn);
}

GeasStatus geas_store_rollback(GeasStore* s) {
    if (!s || !s->backend.rollback) return GEAS_ERR_STORE;
    return s->backend.rollback(s->conn);
}

/* ---- the park rows ---- */

GeasStatus geas_store_park_put(GeasStore* s, const GeasStoreParkRow* row) {
    if (!s || !row) return GEAS_ERR_TYPE;
    return s->backend.park_put(s->conn, row);
}

GeasStatus geas_store_park_get(GeasStore* s, const GeasString* key, const GeasStoreAlloc* alloc,
                               GeasStoreParkRow* out, int* is_found) {
    if (!s || !key || !alloc || !alloc->bytes || !out || !is_found) return GEAS_ERR_TYPE;
    memset(out, 0, sizeof(*out));
    *is_found = 0;
    return s->backend.park_get(s->conn, key, alloc, out, is_found);
}

GeasStatus geas_store_park_take(GeasStore* s, const GeasStoreParkRow* expected, int* is_taken) {
    if (!s || !expected || !is_taken) return GEAS_ERR_TYPE;
    *is_taken = 0;
    return s->backend.park_take(s->conn, expected, is_taken);
}

/* ---- the keyed rows ---- */

/* Whether a keyed call names a schema it can run against */
static int schema_ok(const GeasSchemaDesc* schema) {
    return schema && schema->table && schema->ncols > 0 && schema->cols;
}

GeasStatus geas_store_row_find(GeasStore* s, const GeasSchemaDesc* schema, const GeasValue* key,
                               const GeasStoreAlloc* alloc, GeasValue* row_out, int* is_found) {
    if (!s || !schema_ok(schema) || !key || !alloc || !alloc->bytes || !row_out || !is_found)
        return GEAS_ERR_TYPE;
    memset(row_out, 0, sizeof(*row_out));
    *is_found = 0;
    if (!s->backend.row_find) return GEAS_ERR_STORE;
    return s->backend.row_find(s->conn, schema, key, alloc, row_out, is_found);
}

GeasStatus geas_store_row_insert(GeasStore* s, const GeasSchemaDesc* schema,
                                 const GeasValue* cols) {
    if (!s || !schema_ok(schema) || !cols) return GEAS_ERR_TYPE;
    if (!s->backend.row_insert) return GEAS_ERR_STORE;
    return s->backend.row_insert(s->conn, schema, cols);
}

GeasStatus geas_store_row_update(GeasStore* s, const GeasSchemaDesc* schema,
                                 const GeasValue* key, const GeasValue* cols) {
    if (!s || !schema_ok(schema) || !key || !cols) return GEAS_ERR_TYPE;
    if (!s->backend.row_update) return GEAS_ERR_STORE;
    return s->backend.row_update(s->conn, schema, key, cols);
}

GeasStatus geas_store_row_delete(GeasStore* s, const GeasSchemaDesc* schema,
                                 const GeasValue* key) {
    if (!s || !schema_ok(schema) || !key) return GEAS_ERR_TYPE;
    if (!s->backend.row_delete) return GEAS_ERR_STORE;
    return s->backend.row_delete(s->conn, schema, key);
}

/* ---- the backend's own words ---- */

void* geas_store_native(GeasStore* s) {
    if (!s || !s->backend.native) return NULL;
    return s->backend.native(s->conn);
}

const char* geas_store_error(GeasStore* s) {
    if (!s || !s->backend.error) return NULL;
    return s->backend.error(s->conn);
}
