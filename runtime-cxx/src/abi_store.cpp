// The store surface of geas_store.h on a connection: open and close, the
// scheme registration, the SQL entries, the transactions, the park rows,
// the keyed rows, and the backend's own words. The Store calls whose ctx is
// an instance are the core's shims over the halves in storeops.cpp and
// storeagg.cpp
#include <cstring>

#include "runtime.hpp"
#include "status.hpp"
#include "store.hpp"

using namespace geas::rt;

// ---- opening ----

GEAS_EXPORT GeasStatus geas_store_open(const char* dsn, GeasStore** out) {
    if (!out) return GEAS_ERR_TYPE;
    return toC(storeOpenSQLite(dsn, out));
}

GEAS_EXPORT GeasStatus geas_store_open_rt(GeasRuntime* rt, const char* dsn, GeasStore** out) {
    if (!out) return GEAS_ERR_TYPE;
    *out = nullptr;
    if (!rt) return GEAS_ERR_TYPE;
    return toC(storeOpen(*rt, dsn, out));
}

GEAS_EXPORT void geas_store_close(GeasStore* s) {
    storeClose(s);
}

GEAS_EXPORT GeasStatus geas_store_register_backend(GeasRuntime* rt, const char* scheme,
                                                   const GeasStoreBackend* backend, void* user) {
    if (!rt || !scheme || !backend) return GEAS_ERR_TYPE;
    return toC(storeRegister(*rt, scheme, *backend, user));
}

GEAS_EXPORT const GeasStoreBackend* geas_store_sqlite_backend(void) {
    return &sqliteBackend();
}

// ---- SQL ----

GEAS_EXPORT GeasStatus geas_store_exec(GeasStore* s, const char* sql) {
    if (!s || !sql) return GEAS_ERR_STORE;
    return toC(storeExec(*s, sql));
}

GEAS_EXPORT GeasStatus geas_store_exec_params(GeasStore* s, const char* sql,
                                              const GeasValue* params, size_t nparams,
                                              uint64_t* affected) {
    if (!s || !sql) return GEAS_ERR_STORE;
    return toC(storeExecParams(*s, sql, params, nparams, affected));
}

// The names never reach the backend, since the record a row becomes is
// positional
GEAS_EXPORT GeasStatus geas_store_query(GeasStore* s, const char* sql, const GeasValue* params,
                                        size_t nparams, const uint32_t* col_types,
                                        const GeasString*, size_t ncols,
                                        const GeasStoreAlloc* alloc, GeasValue* rows_out) {
    if (!rows_out) return GEAS_ERR_TYPE;
    memset(static_cast<void*>(rows_out), 0, sizeof(*rows_out));
    if (!s || !sql) return GEAS_ERR_STORE;
    return toC(storeQuery(*s, sql, params, nparams, col_types, ncols, alloc, *rows_out));
}

// ---- schema and transactions ----

GEAS_EXPORT GeasStatus geas_store_reconcile(GeasStore* s, const GeasSchemaDesc* schema) {
    if (!s) return GEAS_ERR_STORE;
    return toC(storeReconcile(*s, schema));
}

GEAS_EXPORT GeasStatus geas_store_begin(GeasStore* s) {
    if (!s) return GEAS_ERR_STORE;
    return toC(storeBegin(*s));
}

GEAS_EXPORT GeasStatus geas_store_commit(GeasStore* s) {
    if (!s) return GEAS_ERR_STORE;
    return toC(storeCommit(*s));
}

GEAS_EXPORT GeasStatus geas_store_rollback(GeasStore* s) {
    if (!s) return GEAS_ERR_STORE;
    return toC(storeRollback(*s));
}

// ---- the park rows ----

GEAS_EXPORT GeasStatus geas_store_park_put(GeasStore* s, const GeasStoreParkRow* row) {
    if (!s || !row) return GEAS_ERR_TYPE;
    return toC(storeParkPut(*s, *row));
}

GEAS_EXPORT GeasStatus geas_store_park_get(GeasStore* s, const GeasString* key,
                                           const GeasStoreAlloc* alloc, GeasStoreParkRow* out,
                                           int* is_found) {
    if (!s || !key || !alloc || !alloc->bytes || !out || !is_found) return GEAS_ERR_TYPE;
    return toC(storeParkGet(*s, *key, *alloc, *out, *is_found));
}

GEAS_EXPORT GeasStatus geas_store_park_take(GeasStore* s, const GeasStoreParkRow* expected,
                                            int* is_taken) {
    if (!s || !expected || !is_taken) return GEAS_ERR_TYPE;
    return toC(storeParkTake(*s, *expected, *is_taken));
}

// ---- the keyed rows ----

GEAS_EXPORT GeasStatus geas_store_row_find(GeasStore* s, const GeasSchemaDesc* schema,
                                           const GeasValue* key, const GeasStoreAlloc* alloc,
                                           GeasValue* row_out, int* is_found) {
    if (!s || !schemaUsable(schema) || !key || !alloc || !alloc->bytes || !row_out || !is_found) {
        return GEAS_ERR_TYPE;
    }
    return toC(storeRowFind(*s, *schema, *key, *alloc, *row_out, *is_found));
}

GEAS_EXPORT GeasStatus geas_store_row_insert(GeasStore* s, const GeasSchemaDesc* schema,
                                             const GeasValue* cols) {
    if (!s || !schemaUsable(schema) || !cols) return GEAS_ERR_TYPE;
    return toC(storeRowInsert(*s, *schema, cols));
}

GEAS_EXPORT GeasStatus geas_store_row_update(GeasStore* s, const GeasSchemaDesc* schema,
                                             const GeasValue* key, const GeasValue* cols) {
    if (!s || !schemaUsable(schema) || !key || !cols) return GEAS_ERR_TYPE;
    return toC(storeRowUpdate(*s, *schema, *key, cols));
}

GEAS_EXPORT GeasStatus geas_store_row_delete(GeasStore* s, const GeasSchemaDesc* schema,
                                             const GeasValue* key) {
    if (!s || !schemaUsable(schema) || !key) return GEAS_ERR_TYPE;
    return toC(storeRowDelete(*s, *schema, *key));
}

// ---- the backend's own words ----

GEAS_EXPORT void* geas_store_native(GeasStore* s) {
    if (!s) return nullptr;
    return storeNative(*s);
}

GEAS_EXPORT const char* geas_store_error(GeasStore* s) {
    if (!s) return nullptr;
    return storeError(*s);
}
