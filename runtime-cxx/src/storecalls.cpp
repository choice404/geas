// The calls on one connection, each handed to the backend entry of the same
// name. An optional entry the backend left NULL answers Store without
// touching the backend; the five required ones are always there, since a
// registration refuses a table without them
#include <cstring>

#include "store.hpp"

namespace geas::rt {

// ---- SQL ----

Status storeExec(GeasStore& s, const char* sql) {
    if (!s.backend.exec) return Status::Store;
    return fromC(s.backend.exec(s.conn, sql));
}

Status storeExecParams(GeasStore& s, const char* sql, const GeasValue* params, size_t nparams,
                       uint64_t* affected) {
    if (!s.backend.exec_params) return Status::Store;
    return fromC(s.backend.exec_params(s.conn, sql, params, nparams, affected));
}

Status storeQuery(GeasStore& s, const char* sql, const GeasValue* params, size_t nparams,
                  const uint32_t* colTypes, size_t ncols, const GeasStoreAlloc* alloc,
                  GeasValue& rowsOut) {
    memset(static_cast<void*>(&rowsOut), 0, sizeof(rowsOut));
    if (!s.backend.query) return Status::Store;
    return fromC(s.backend.query(s.conn, sql, params, nparams, colTypes, ncols, alloc, &rowsOut));
}

// ---- schema and transactions ----

Status storeReconcile(GeasStore& s, const GeasSchemaDesc* schema) {
    if (!s.backend.reconcile) return Status::Store;
    return fromC(s.backend.reconcile(s.conn, schema));
}

Status storeBegin(GeasStore& s) {
    if (!s.backend.begin) return Status::Store;
    return fromC(s.backend.begin(s.conn));
}

Status storeCommit(GeasStore& s) {
    if (!s.backend.commit) return Status::Store;
    return fromC(s.backend.commit(s.conn));
}

Status storeRollback(GeasStore& s) {
    if (!s.backend.rollback) return Status::Store;
    return fromC(s.backend.rollback(s.conn));
}

// ---- the park rows ----

Status storeParkPut(GeasStore& s, const GeasStoreParkRow& row) {
    return fromC(s.backend.park_put(s.conn, &row));
}

Status storeParkGet(GeasStore& s, const GeasString& key, const GeasStoreAlloc& alloc,
                    GeasStoreParkRow& out, int& isFound) {
    memset(static_cast<void*>(&out), 0, sizeof(out));
    isFound = 0;
    return fromC(s.backend.park_get(s.conn, &key, &alloc, &out, &isFound));
}

Status storeParkTake(GeasStore& s, const GeasStoreParkRow& expected, int& isTaken) {
    isTaken = 0;
    return fromC(s.backend.park_take(s.conn, &expected, &isTaken));
}

// ---- the keyed rows ----

bool schemaUsable(const GeasSchemaDesc* schema) {
    return schema && schema->table && schema->ncols > 0 && schema->cols;
}

Status storeRowFind(GeasStore& s, const GeasSchemaDesc& schema, const GeasValue& key,
                    const GeasStoreAlloc& alloc, GeasValue& rowOut, int& isFound) {
    memset(static_cast<void*>(&rowOut), 0, sizeof(rowOut));
    isFound = 0;
    if (!s.backend.row_find) return Status::Store;
    return fromC(s.backend.row_find(s.conn, &schema, &key, &alloc, &rowOut, &isFound));
}

Status storeRowInsert(GeasStore& s, const GeasSchemaDesc& schema, const GeasValue* cols) {
    if (!s.backend.row_insert) return Status::Store;
    return fromC(s.backend.row_insert(s.conn, &schema, cols));
}

Status storeRowUpdate(GeasStore& s, const GeasSchemaDesc& schema, const GeasValue& key,
                      const GeasValue* cols) {
    if (!s.backend.row_update) return Status::Store;
    return fromC(s.backend.row_update(s.conn, &schema, &key, cols));
}

Status storeRowDelete(GeasStore& s, const GeasSchemaDesc& schema, const GeasValue& key) {
    if (!s.backend.row_delete) return Status::Store;
    return fromC(s.backend.row_delete(s.conn, &schema, &key));
}

// ---- the backend's own words ----

void* storeNative(GeasStore& s) {
    return s.backend.native ? s.backend.native(s.conn) : nullptr;
}

const char* storeError(GeasStore& s) {
    return s.backend.error ? s.backend.error(s.conn) : nullptr;
}

}  // namespace geas::rt
