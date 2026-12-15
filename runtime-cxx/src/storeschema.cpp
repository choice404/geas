// The reconcile of the built in backend: an absent table is created from the
// schema, the first column its primary key, and a present one is checked
// column for column against it, a divergence TYPE. No ALTER is ever issued
// on a schema's table
#include <cstdio>
#include <cstring>

#include "../../runtime/third_party/sqlite3.h"
#include "store.hpp"

namespace geas::rt {

sqlite3* sqliteHandle(void* conn);

namespace {

// The PRAGMA text's buffer, the table name clipped past it
constexpr size_t pragmaCap = 128 + 64;

// The SQLite column type a scalar tag declares, nullptr for a composite
const char* sqlType(uint32_t ty) {
    switch (ty) {
    case GEAS_TY_INT:
    case GEAS_TY_UINT:
    case GEAS_TY_BOOL:
    case GEAS_TY_BYTE:
    case GEAS_TY_CHAR:
        return "INTEGER";
    case GEAS_TY_FLOAT:
        return "REAL";
    case GEAS_TY_STRING:
        return "TEXT";
    default:
        return nullptr;
    }
}

// Whether s is a plain SQL identifier, the only text DDL interpolates
bool identOk(const char* s) {
    if (!s || !*s) return false;
    for (const char* p = s; *p; p++) {
        unsigned char c = static_cast<unsigned char>(*p);
        bool isAlpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
        bool isDigit = c >= '0' && c <= '9';
        if (p == s && !isAlpha) return false;
        if (!isAlpha && !isDigit) return false;
    }
    return true;
}

// Case insensitive ascii equality
bool asciiIeq(const char* a, const char* b) {
    for (;; a++, b++) {
        unsigned char ca = static_cast<unsigned char>(*a);
        unsigned char cb = static_cast<unsigned char>(*b);
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca + 32);
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb + 32);
        if (ca != cb) return false;
        if (!ca) return true;
    }
}

sqlite3_stmt* preparePragma(sqlite3* db, const GeasSchemaDesc& schema) {
    char pragma[pragmaCap];
    snprintf(pragma, sizeof(pragma), "PRAGMA table_info(%s)", schema.table);
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, pragma, -1, &stmt, nullptr) == SQLITE_OK) return stmt;
    sqlite3_finalize(stmt);
    return nullptr;
}

// One CREATE TABLE from the schema, every column at its mapped type
GeasStatus createTable(void* conn, const GeasSchemaDesc& schema) {
    for (uint32_t i = 0; i < schema.ncols; i++) {
        if (!sqlType(schema.cols[i].ty)) return GEAS_ERR_TYPE;
        if (!identOk(schema.cols[i].name)) return GEAS_ERR_STORE;
    }
    SqlText q;
    q.add("CREATE TABLE ");
    q.add(schema.table);
    q.add("(");
    for (uint32_t i = 0; i < schema.ncols; i++) {
        if (i) q.add(", ");
        q.add(schema.cols[i].name);
        q.add(" ");
        q.add(sqlType(schema.cols[i].ty));
        if (i == 0) q.add(" PRIMARY KEY");
    }
    q.add(")");
    const char* sql = q.text();
    GeasStatus st = sql ? sqliteExec(conn, sql) : GEAS_ERR_OOM;
    q.freeAll();
    return st;
}

// Whether the table_info row the statement stands on is column i
bool columnMatches(sqlite3_stmt* stmt, const GeasSchemaDesc& schema, uint32_t i) {
    const auto* name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    const auto* type = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
    const char* want = sqlType(schema.cols[i].ty);
    if (!name || !type || !want) return false;
    return strcmp(name, schema.cols[i].name) == 0 && asciiIeq(type, want);
}

// The live table against the schema, column for column in order
GeasStatus validateTable(sqlite3* db, const GeasSchemaDesc& schema) {
    sqlite3_stmt* stmt = preparePragma(db, schema);
    if (!stmt) return GEAS_ERR_STORE;
    uint32_t i = 0;
    int rc;
    GeasStatus st = GEAS_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        if (i >= schema.ncols || !columnMatches(stmt, schema, i)) {
            st = GEAS_ERR_TYPE;
            break;
        }
        i++;
    }
    sqlite3_finalize(stmt);
    if (st != GEAS_OK) return st;
    if (rc != SQLITE_DONE && rc != SQLITE_ROW) return GEAS_ERR_STORE;
    return i == schema.ncols ? GEAS_OK : GEAS_ERR_TYPE;
}

}  // namespace

GeasStatus sqliteReconcile(void* conn, const GeasSchemaDesc* schema) {
    sqlite3* db = sqliteHandle(conn);
    if (!db || !schema || !schema->table) return GEAS_ERR_STORE;
    if (schema->ncols == 0) return GEAS_ERR_TYPE;
    if (!identOk(schema->table)) return GEAS_ERR_STORE;
    // table_info over an absent table yields no row, the create path
    sqlite3_stmt* stmt = preparePragma(db, *schema);
    if (!stmt) return GEAS_ERR_STORE;
    bool isPresent = sqlite3_step(stmt) == SQLITE_ROW;
    sqlite3_finalize(stmt);
    if (isPresent) return validateTable(db, *schema);
    return createTable(conn, *schema);
}

}  // namespace geas::rt
