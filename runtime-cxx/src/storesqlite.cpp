// The keyed row entries of the built in backend and the GeasStoreBackend
// table that puts SQLite behind the seam like any other backend. Each entry
// is one statement of storesql.cpp run through the core, so a file this
// backend writes holds the bytes it always held
#include <cstdlib>
#include <cstring>

#include "store.hpp"

namespace geas::rt {

namespace {

GeasStatus rowFind(void* conn, const GeasSchemaDesc* schema, const GeasValue* key,
                   const GeasStoreAlloc* alloc, GeasValue* rowOut, int* isFound) {
    *isFound = 0;
    SqlText q;
    sqlRowSelect(q, *schema);
    const char* sql = q.text();
    auto* types = static_cast<uint32_t*>(malloc(static_cast<size_t>(schema->ncols) * sizeof(uint32_t)));
    GeasStatus st = GEAS_ERR_OOM;
    if (sql && types) {
        for (uint32_t i = 0; i < schema->ncols; i++) types[i] = schema->cols[i].ty;
        GeasValue rows;
        st = sqliteQuery(conn, sql, key, 1, types, schema->ncols, alloc, &rows);
        if (st == GEAS_OK && rows.as.list.len > 0) {
            *rowOut = static_cast<const GeasValue*>(rows.as.list.data)[0];
            *isFound = 1;
        }
    }
    q.freeAll();
    free(types);
    return st;
}

GeasStatus rowInsert(void* conn, const GeasSchemaDesc* schema, const GeasValue* cols) {
    SqlText q;
    sqlRowInsert(q, *schema);
    const char* sql = q.text();
    GeasStatus st = sql ? sqliteExecParams(conn, sql, cols, schema->ncols, nullptr) : GEAS_ERR_OOM;
    q.freeAll();
    return st;
}

// The row's columns then the key, bound in that order
GeasStatus rowUpdate(void* conn, const GeasSchemaDesc* schema, const GeasValue* key,
                     const GeasValue* cols) {
    SqlText q;
    sqlRowUpdate(q, *schema);
    const char* sql = q.text();
    size_t n = static_cast<size_t>(schema->ncols) + 1;
    auto* params = static_cast<GeasValue*>(malloc(n * sizeof(GeasValue)));
    GeasStatus st = GEAS_ERR_OOM;
    if (sql && params) {
        memcpy(static_cast<void*>(params), cols, schema->ncols * sizeof(GeasValue));
        params[schema->ncols] = *key;
        st = sqliteExecParams(conn, sql, params, n, nullptr);
    }
    q.freeAll();
    free(params);
    return st;
}

GeasStatus rowDelete(void* conn, const GeasSchemaDesc* schema, const GeasValue* key) {
    SqlText q;
    sqlRowDelete(q, *schema);
    const char* sql = q.text();
    GeasStatus st = sql ? sqliteExecParams(conn, sql, key, 1, nullptr) : GEAS_ERR_OOM;
    q.freeAll();
    return st;
}

constexpr GeasStoreBackend sqliteTable = {
    .size = static_cast<uint32_t>(sizeof(GeasStoreBackend)),
    .open = sqliteOpen,
    .close = sqliteClose,
    .park_put = sqliteParkPut,
    .park_get = sqliteParkGet,
    .park_take = sqliteParkTake,
    .begin = sqliteBegin,
    .commit = sqliteCommit,
    .rollback = sqliteRollback,
    .reconcile = sqliteReconcile,
    .row_find = rowFind,
    .row_insert = rowInsert,
    .row_update = rowUpdate,
    .row_delete = rowDelete,
    .exec = sqliteExec,
    .exec_params = sqliteExecParams,
    .query = sqliteQuery,
    .error = sqliteError,
    .native = sqliteNative,
};

}  // namespace

const GeasStoreBackend& sqliteBackend() {
    return sqliteTable;
}

}  // namespace geas::rt
