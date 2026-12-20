/* cross_rows: the park rows of a store file, read and copied through
 * SQLite alone, never through the runtime that wrote them. The dump prints
 * every column but gen, sorted by key, so two engines that parked the same
 * walk print the same text. The older copy takes a store row by row into a
 * fresh file with each flow blob in an older version's spelling,
 * cross_blob.c, or into the ten column table a runtime kept before the
 * flow and gen columns, which the first resume brings forward */
#include "cross.h"

#include "sqlite3.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char* const k_table_now =
    "CREATE TABLE IF NOT EXISTS geas_park (pkey TEXT PRIMARY KEY, contract TEXT, "
    "version INTEGER, shape_hash INTEGER, state INTEGER, signed_at INTEGER, "
    "vows BLOB, latches BLOB, errs BLOB, subtxn BLOB, flow BLOB, gen INTEGER)";
static const char* const k_table_first =
    "CREATE TABLE geas_park (pkey TEXT PRIMARY KEY, contract TEXT, version INTEGER, "
    "shape_hash INTEGER, state INTEGER, signed_at INTEGER, vows BLOB, latches BLOB, "
    "errs BLOB, subtxn BLOB)";
static const char* const k_table_clock =
    "CREATE TABLE IF NOT EXISTS cross_clock (n INTEGER PRIMARY KEY, now INTEGER)";

enum { COL_FLOW = 10, FIRST_COLS = 10, NOW_COLS = 12 };

static int fail(sqlite3* db, const char* what) {
    printf("cross_rows: %s: %s\n", what, db ? sqlite3_errmsg(db) : "no store");
    return 1;
}

static int run(sqlite3* db, const char* sql) {
    if (sqlite3_exec(db, sql, NULL, NULL, NULL) == SQLITE_OK) return 0;
    return fail(db, sql);
}

/* ---- the dump ---- */

static void dump_cell(sqlite3_stmt* stmt, int i) {
    int type = sqlite3_column_type(stmt, i);
    if (type == SQLITE_NULL) {
        printf("null");
        return;
    }
    if (type == SQLITE_INTEGER) {
        printf("i%lld", (long long)sqlite3_column_int64(stmt, i));
        return;
    }
    const uint8_t* bytes = sqlite3_column_blob(stmt, i);
    int n = sqlite3_column_bytes(stmt, i);
    printf("%c", type == SQLITE_TEXT ? 't' : 'x');
    for (int k = 0; k < n; k++) printf("%02x", bytes[k]);
}

/* The flow blob's version, format 1 for a row with none */
static void dump_version(sqlite3_stmt* stmt, int flow_col) {
    const uint8_t* flow = flow_col >= 0 ? sqlite3_column_blob(stmt, flow_col) : NULL;
    int n = flow ? sqlite3_column_bytes(stmt, flow_col) : 0;
    if (n >= 8) printf(" | blob v%u\n", (unsigned)flow[4]);
    else printf(" | format 1\n");
}

/* One row: every column but gen, then the version of its flow blob */
static void dump_row(sqlite3_stmt* stmt) {
    int flow_col = -1;
    printf("row");
    for (int i = 0; i < sqlite3_column_count(stmt); i++) {
        const char* name = sqlite3_column_name(stmt, i);
        if (strcmp(name, "gen") == 0) continue;
        if (strcmp(name, "flow") == 0) flow_col = i;
        printf(" %s=", name);
        dump_cell(stmt, i);
    }
    dump_version(stmt, flow_col);
}

int cross_dump_rows(const char* path) {
    sqlite3* db = NULL;
    sqlite3_stmt* stmt = NULL;
    int rows = 0;
    if (sqlite3_open(path, &db) != SQLITE_OK ||
        sqlite3_prepare_v2(db, "SELECT * FROM geas_park ORDER BY pkey", -1, &stmt, NULL) != SQLITE_OK) {
        printf("rows none\n");
        sqlite3_close(db);
        return 0;
    }
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        dump_row(stmt);
        rows++;
    }
    sqlite3_finalize(stmt);
    sqlite3_close(db);
    printf("rows %d\n", rows);
    return rows;
}

int cross_dump_key(const char* path, const char* key) {
    sqlite3* db = NULL;
    sqlite3_stmt* stmt = NULL;
    int rows = 0;
    if (sqlite3_open(path, &db) == SQLITE_OK &&
        sqlite3_prepare_v2(db, "SELECT * FROM geas_park WHERE pkey = ?", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_blob(stmt, 1, key, (int)strlen(key), SQLITE_STATIC);
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            dump_row(stmt);
            rows++;
        }
    }
    sqlite3_finalize(stmt);
    sqlite3_close(db);
    if (rows == 0) printf("row none %s\n", key);
    return rows;
}

/* ---- the clock beside the rows ---- */

int cross_clock_write(const char* path, const long long* now, uint32_t n) {
    sqlite3* db = NULL;
    sqlite3_stmt* stmt = NULL;
    if (sqlite3_open(path, &db) != SQLITE_OK || run(db, k_table_clock) || run(db, "BEGIN") ||
        sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO cross_clock VALUES (?, ?)", -1, &stmt,
                           NULL) != SQLITE_OK) {
        sqlite3_close(db);
        return 1;
    }
    for (uint32_t i = 0; i < n; i++) {
        sqlite3_bind_int64(stmt, 1, (sqlite3_int64)i);
        sqlite3_bind_int64(stmt, 2, (sqlite3_int64)now[i]);
        sqlite3_step(stmt);
        sqlite3_reset(stmt);
    }
    sqlite3_finalize(stmt);
    int is_failed = run(db, "COMMIT");
    sqlite3_close(db);
    return is_failed;
}

int cross_clock_read(const char* path, long long* now, uint32_t n) {
    sqlite3* db = NULL;
    sqlite3_stmt* stmt = NULL;
    if (sqlite3_open(path, &db) != SQLITE_OK ||
        sqlite3_prepare_v2(db, "SELECT n, now FROM cross_clock", -1, &stmt, NULL) != SQLITE_OK) {
        sqlite3_close(db);
        return 1;
    }
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        sqlite3_int64 i = sqlite3_column_int64(stmt, 0);
        if (i >= 0 && i < (sqlite3_int64)n) now[i] = (long long)sqlite3_column_int64(stmt, 1);
    }
    sqlite3_finalize(stmt);
    sqlite3_close(db);
    return 0;
}

/* ---- the older copy ---- */

/* Binds one row's flow in the spelling asked for and prints what it became */
static int bind_flow(sqlite3_stmt* from, sqlite3_stmt* into, int version) {
    const uint8_t* flow = sqlite3_column_blob(from, COL_FLOW);
    size_t len = (size_t)sqlite3_column_bytes(from, COL_FLOW);
    uint8_t* older = malloc(len ? len : 1);
    size_t older_len = 0;
    int wrote = older && flow ? cross_flow_older(flow, len, version, older, &older_len) : 0;
    printf("older %s: blob v%d\n", (const char*)sqlite3_column_text(from, 0), wrote);
    if (wrote) sqlite3_bind_blob(into, COL_FLOW + 1, older, (int)older_len, SQLITE_TRANSIENT);
    free(older);
    return wrote ? 0 : 1;
}

static int copy_rows(sqlite3* src, sqlite3* dst, int version) {
    int ncols = version == CROSS_FORMAT_1 ? FIRST_COLS : NOW_COLS;
    const char* insert = version == CROSS_FORMAT_1
        ? "INSERT INTO geas_park VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"
        : "INSERT INTO geas_park VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)";
    sqlite3_stmt* from = NULL;
    sqlite3_stmt* into = NULL;
    if (sqlite3_prepare_v2(src, "SELECT * FROM geas_park ORDER BY pkey", -1, &from, NULL) != SQLITE_OK)
        return fail(src, "read the rows");
    if (sqlite3_prepare_v2(dst, insert, -1, &into, NULL) != SQLITE_OK) return fail(dst, "write a row");
    int is_failed = 0;
    while (!is_failed && sqlite3_step(from) == SQLITE_ROW) {
        for (int i = 0; i < ncols; i++) sqlite3_bind_value(into, i + 1, sqlite3_column_value(from, i));
        if (version == CROSS_FORMAT_1) printf("older %s: format 1\n", (const char*)sqlite3_column_text(from, 0));
        else is_failed = bind_flow(from, into, version);
        if (!is_failed && sqlite3_step(into) != SQLITE_DONE) is_failed = fail(dst, "insert");
        sqlite3_reset(into);
    }
    sqlite3_finalize(from);
    sqlite3_finalize(into);
    return is_failed;
}

static int copy_clock(sqlite3* src, sqlite3* dst) {
    sqlite3_stmt* from = NULL;
    sqlite3_stmt* into = NULL;
    if (sqlite3_prepare_v2(src, "SELECT n, now FROM cross_clock", -1, &from, NULL) != SQLITE_OK)
        return fail(src, "read the clock");
    if (sqlite3_prepare_v2(dst, "INSERT INTO cross_clock VALUES (?, ?)", -1, &into, NULL) != SQLITE_OK)
        return fail(dst, "write the clock");
    while (sqlite3_step(from) == SQLITE_ROW) {
        sqlite3_bind_int64(into, 1, sqlite3_column_int64(from, 0));
        sqlite3_bind_int64(into, 2, sqlite3_column_int64(from, 1));
        sqlite3_step(into);
        sqlite3_reset(into);
    }
    sqlite3_finalize(from);
    sqlite3_finalize(into);
    return 0;
}

int cross_downgrade(const char* src_path, const char* dst_path, int version) {
    sqlite3* src = NULL;
    sqlite3* dst = NULL;
    remove(dst_path);
    int is_failed = sqlite3_open(src_path, &src) != SQLITE_OK || sqlite3_open(dst_path, &dst) != SQLITE_OK;
    if (is_failed) fail(NULL, "open");
    is_failed = is_failed || run(dst, version == CROSS_FORMAT_1 ? k_table_first : k_table_now) ||
                run(dst, k_table_clock) || run(dst, "BEGIN") || copy_rows(src, dst, version) ||
                copy_clock(src, dst) || run(dst, "COMMIT");
    sqlite3_close(src);
    sqlite3_close(dst);
    return is_failed;
}
