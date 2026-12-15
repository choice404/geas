// The SQLite core of the built in backend: this file binds, steps, and reads
// statements, and everything else the backend does is SQL run through it.
// A row is flat, so a parameter or a column that is not a scalar is TYPE
// before a byte moves, and every row a query builds, its fields, its string
// bytes, and the list backbone, comes from the caller's GeasStoreAlloc, so
// the core owns no result heap of its own
#include <cstring>

#include "../../runtime/third_party/sqlite3.h"
#include "store.hpp"

namespace geas::rt {

namespace {

// The milliseconds a writer waits on another connection before its call
// answers Store
constexpr int busyTimeoutMs = 5000;

struct SqliteConn {
    sqlite3* db;
};

bool tagScalar(uint32_t ty) {
    switch (ty) {
    case GEAS_TY_INT:
    case GEAS_TY_UINT:
    case GEAS_TY_FLOAT:
    case GEAS_TY_BOOL:
    case GEAS_TY_BYTE:
    case GEAS_TY_CHAR:
    case GEAS_TY_STRING:
        return true;
    default:
        return false;
    }
}

GeasStatus okOrStore(int rc) {
    return rc == SQLITE_OK ? GEAS_OK : GEAS_ERR_STORE;
}

// Binds one value into slot idx, one based. A UInt crosses by its bit
// pattern, a String as a blob so a byte is a byte in a TEXT column, copied
// by SQLite so the caller keeps its bytes
GeasStatus bindOne(sqlite3_stmt* stmt, int idx, const GeasValue& v) {
    switch (v.ty) {
    case GEAS_TY_INT:
        return okOrStore(sqlite3_bind_int64(stmt, idx, v.as.i));
    case GEAS_TY_UINT:
        return okOrStore(sqlite3_bind_int64(stmt, idx, static_cast<sqlite3_int64>(v.as.u)));
    case GEAS_TY_FLOAT:
        return okOrStore(sqlite3_bind_double(stmt, idx, v.as.f));
    case GEAS_TY_BOOL:
    case GEAS_TY_BYTE:
        return okOrStore(sqlite3_bind_int64(stmt, idx, static_cast<sqlite3_int64>(v.as.b)));
    case GEAS_TY_CHAR:
        return okOrStore(sqlite3_bind_int64(stmt, idx, static_cast<sqlite3_int64>(v.as.ch)));
    case GEAS_TY_STRING: {
        const void* p = v.as.s.len ? static_cast<const void*>(v.as.s.ptr) : "";
        return okOrStore(sqlite3_bind_blob(stmt, idx, p, static_cast<int>(v.as.s.len),
                                           SQLITE_TRANSIENT));
    }
    default:
        return GEAS_ERR_TYPE;
    }
}

// A count that disagrees with the placeholders is Store, a non scalar TYPE,
// and the first of either stops the bind
GeasStatus bindParams(sqlite3_stmt* stmt, const GeasValue* params, size_t nparams) {
    if (sqlite3_bind_parameter_count(stmt) != static_cast<int>(nparams)) return GEAS_ERR_STORE;
    for (size_t i = 0; i < nparams; i++) {
        GeasStatus st = bindOne(stmt, static_cast<int>(i) + 1, params[i]);
        if (st != GEAS_OK) return st;
    }
    return GEAS_OK;
}

// Copies a blob column's bytes through alloc
GeasStatus readText(sqlite3_stmt* stmt, int i, const GeasStoreAlloc& alloc, GeasValue& f) {
    const void* blob = sqlite3_column_blob(stmt, i);
    int nb = sqlite3_column_bytes(stmt, i);
    uint8_t* dst = nullptr;
    if (nb > 0) {
        dst = alloc.bytes(alloc.ctx, static_cast<uint64_t>(nb));
        if (!dst) return GEAS_ERR_OOM;
        memcpy(dst, blob, static_cast<size_t>(nb));
    }
    f.as.s.ptr = dst;
    f.as.s.len = static_cast<uint64_t>(nb > 0 ? nb : 0);
    return GEAS_OK;
}

GeasStatus readField(sqlite3_stmt* stmt, int i, uint32_t ty, const GeasStoreAlloc& alloc,
                     GeasValue& f) {
    f.ty = ty;
    f.tag = 0;
    switch (ty) {
    case GEAS_TY_INT: f.as.i = sqlite3_column_int64(stmt, i); return GEAS_OK;
    case GEAS_TY_UINT: f.as.u = static_cast<uint64_t>(sqlite3_column_int64(stmt, i)); return GEAS_OK;
    case GEAS_TY_FLOAT: f.as.f = sqlite3_column_double(stmt, i); return GEAS_OK;
    case GEAS_TY_BOOL: f.as.b = sqlite3_column_int64(stmt, i) ? 1 : 0; return GEAS_OK;
    case GEAS_TY_BYTE: f.as.b = static_cast<uint8_t>(sqlite3_column_int64(stmt, i)); return GEAS_OK;
    case GEAS_TY_CHAR: f.as.ch = static_cast<uint32_t>(sqlite3_column_int64(stmt, i)); return GEAS_OK;
    case GEAS_TY_STRING: return readText(stmt, i, alloc, f);
    default: return GEAS_ERR_TYPE;
    }
}

// One record from the current result row, its fields typed by colTypes
GeasStatus readRow(sqlite3_stmt* stmt, const uint32_t* colTypes, size_t ncols,
                   const GeasStoreAlloc& alloc, GeasValue& rec) {
    GeasValue* fields = nullptr;
    if (ncols) {
        fields = reinterpret_cast<GeasValue*>(alloc.bytes(alloc.ctx, ncols * sizeof(GeasValue)));
        if (!fields) return GEAS_ERR_OOM;
        memset(static_cast<void*>(fields), 0, ncols * sizeof(GeasValue));
    }
    for (size_t i = 0; i < ncols; i++) {
        if (!tagScalar(colTypes[i])) return GEAS_ERR_TYPE;
        GeasStatus st = readField(stmt, static_cast<int>(i), colTypes[i], alloc, fields[i]);
        if (st != GEAS_OK) return st;
    }
    memset(static_cast<void*>(&rec), 0, sizeof(rec));
    rec.ty = GEAS_TY_RECORD;
    rec.as.list.data = fields;
    rec.as.list.len = ncols;
    rec.as.list.cap = ncols;
    return GEAS_OK;
}

// Prepares sql, nullptr with the statement finalized when it will not
sqlite3_stmt* prepare(SqliteConn* s, const char* sql) {
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(s->db, sql, -1, &stmt, nullptr) == SQLITE_OK && stmt) return stmt;
    sqlite3_finalize(stmt);
    return nullptr;
}

// The rows a bound statement yields, counted in a first pass and the
// statement reset for the second
GeasStatus countRows(sqlite3_stmt* stmt, uint64_t& n) {
    n = 0;
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) n++;
    if (rc != SQLITE_DONE) return GEAS_ERR_STORE;
    return okOrStore(sqlite3_reset(stmt));
}

// The second pass: each row into its slot of the backbone. A row another
// connection deleted between the passes leaves *j short of n
GeasStatus readRows(sqlite3_stmt* stmt, const uint32_t* colTypes, size_t ncols,
                    const GeasStoreAlloc& alloc, GeasValue* backbone, uint64_t n, uint64_t& j) {
    j = 0;
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW && j < n) {
        GeasStatus st = readRow(stmt, colTypes, ncols, alloc, backbone[j]);
        if (st != GEAS_OK) return st;
        j++;
    }
    if (rc != SQLITE_DONE && rc != SQLITE_ROW) return GEAS_ERR_STORE;
    return GEAS_OK;
}

// Both passes over a prepared and bound statement into rowsOut
GeasStatus queryRun(sqlite3_stmt* stmt, const uint32_t* colTypes, size_t ncols,
                    const GeasStoreAlloc& alloc, GeasValue& rowsOut) {
    uint64_t n = 0;
    GeasStatus st = countRows(stmt, n);
    if (st != GEAS_OK) return st;
    GeasValue* backbone = nullptr;
    if (n) {
        backbone = reinterpret_cast<GeasValue*>(alloc.bytes(alloc.ctx, n * sizeof(GeasValue)));
        if (!backbone) return GEAS_ERR_OOM;
        memset(static_cast<void*>(backbone), 0, static_cast<size_t>(n) * sizeof(GeasValue));
    }
    uint64_t j = 0;
    st = readRows(stmt, colTypes, ncols, alloc, backbone, n, j);
    if (st != GEAS_OK) return st;
    rowsOut.ty = GEAS_TY_LIST;
    rowsOut.as.list.data = j ? backbone : nullptr;
    rowsOut.as.list.len = j;
    rowsOut.as.list.cap = j;
    rowsOut.as.list.elem_ty = GEAS_TY_RECORD;
    return GEAS_OK;
}

}  // namespace

// ---- connections ----

GeasStatus sqliteOpen(void*, const char* target, void** connOut) {
    if (!connOut) return GEAS_ERR_TYPE;
    *connOut = nullptr;
    if (!target) return GEAS_ERR_STORE;
    auto* s = static_cast<SqliteConn*>(malloc(sizeof(SqliteConn)));
    if (!s) return GEAS_ERR_OOM;
    s->db = nullptr;
    int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_URI;
    int rc = sqlite3_open_v2(target, &s->db, flags, nullptr);
    if (rc != SQLITE_OK || !s->db) {
        sqlite3_close(s->db);
        free(s);
        return GEAS_ERR_STORE;
    }
    sqlite3_busy_timeout(s->db, busyTimeoutMs);
    *connOut = s;
    return GEAS_OK;
}

void sqliteClose(void* conn) {
    auto* s = static_cast<SqliteConn*>(conn);
    if (!s) return;
    sqlite3_close(s->db);
    free(s);
}

// ---- statements ----

GeasStatus sqliteExec(void* conn, const char* sql) {
    auto* s = static_cast<SqliteConn*>(conn);
    if (!s || !s->db || !sql) return GEAS_ERR_STORE;
    char* err = nullptr;
    int rc = sqlite3_exec(s->db, sql, nullptr, nullptr, &err);
    if (err) sqlite3_free(err);
    return okOrStore(rc);
}

GeasStatus sqliteExecParams(void* conn, const char* sql, const GeasValue* params,
                            size_t nparams, uint64_t* affected) {
    auto* s = static_cast<SqliteConn*>(conn);
    if (!s || !s->db || !sql) return GEAS_ERR_STORE;
    sqlite3_stmt* stmt = prepare(s, sql);
    if (!stmt) return GEAS_ERR_STORE;
    GeasStatus st = bindParams(stmt, params, nparams);
    if (st != GEAS_OK) {
        sqlite3_finalize(stmt);
        return st;
    }
    // Rows a statement yields here are stepped past, never read
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) return GEAS_ERR_STORE;
    if (affected) *affected = static_cast<uint64_t>(sqlite3_changes64(s->db));
    return GEAS_OK;
}

GeasStatus sqliteQuery(void* conn, const char* sql, const GeasValue* params, size_t nparams,
                       const uint32_t* colTypes, size_t ncols, const GeasStoreAlloc* alloc,
                       GeasValue* rowsOut) {
    auto* s = static_cast<SqliteConn*>(conn);
    if (!rowsOut) return GEAS_ERR_TYPE;
    memset(static_cast<void*>(rowsOut), 0, sizeof(*rowsOut));
    if (!s || !s->db || !sql || !alloc || !alloc->bytes) return GEAS_ERR_STORE;
    if (ncols && !colTypes) return GEAS_ERR_TYPE;
    for (size_t i = 0; i < ncols; i++) {
        if (!tagScalar(colTypes[i])) return GEAS_ERR_TYPE;
    }
    sqlite3_stmt* stmt = prepare(s, sql);
    if (!stmt) return GEAS_ERR_STORE;
    GeasStatus st = GEAS_ERR_TYPE;
    if (static_cast<size_t>(sqlite3_column_count(stmt)) == ncols) {
        st = bindParams(stmt, params, nparams);
    }
    if (st == GEAS_OK) st = queryRun(stmt, colTypes, ncols, *alloc, *rowsOut);
    sqlite3_finalize(stmt);
    return st;
}

// ---- transactions ----

GeasStatus sqliteBegin(void* conn) {
    return sqliteExec(conn, "BEGIN");
}

GeasStatus sqliteCommit(void* conn) {
    return sqliteExec(conn, "COMMIT");
}

GeasStatus sqliteRollback(void* conn) {
    return sqliteExec(conn, "ROLLBACK");
}

// ---- the connection's own words ----

const char* sqliteError(void* conn) {
    auto* s = static_cast<SqliteConn*>(conn);
    if (!s || !s->db) return nullptr;
    return sqlite3_errmsg(s->db);
}

void* sqliteNative(void* conn) {
    auto* s = static_cast<SqliteConn*>(conn);
    return s ? static_cast<void*>(s->db) : nullptr;
}

// The handle reconcile prepares on, storeschema.cpp
sqlite3* sqliteHandle(void* conn) {
    auto* s = static_cast<SqliteConn*>(conn);
    return s ? s->db : nullptr;
}

}  // namespace geas::rt
