// The park table of the built in backend: one table the runtime owns in
// whatever database a dsn names, its DDL, its write, its read, and the
// claim's compare and delete. The statements are the ones every row in the
// field was written and read with, so a table an earlier format made is
// brought forward in place and its rows read back as they always did
#include <cstdlib>
#include <cstring>

#include "store.hpp"

namespace geas::rt {

namespace {

constexpr const char* parkDDL =
    "CREATE TABLE IF NOT EXISTS geas_park ("
    "pkey TEXT PRIMARY KEY, contract TEXT, version INTEGER, "
    "shape_hash INTEGER, state INTEGER, signed_at INTEGER, "
    "vows BLOB, latches BLOB, errs BLOB, subtxn BLOB, flow BLOB, gen INTEGER)";

constexpr const char* parkInsert =
    "INSERT OR REPLACE INTO geas_park (pkey, contract, version, "
    "shape_hash, state, signed_at, vows, latches, errs, subtxn, flow, gen) "
    "VALUES (?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,random() | 1)";

constexpr const char* parkSelect =
    "SELECT contract, version, shape_hash, state, signed_at, "
    "vows, latches, errs, subtxn, flow, coalesce(gen, 0) "
    "FROM geas_park WHERE pkey = ?1";

constexpr const char* parkDelete =
    "DELETE FROM geas_park WHERE pkey = ?1 AND contract = ?2 AND version = ?3 "
    "AND shape_hash = ?4 AND state = ?5 AND signed_at = ?6 "
    "AND coalesce(vows, x'') = ?7 AND coalesce(latches, x'') = ?8 "
    "AND coalesce(errs, x'') = ?9 AND coalesce(subtxn, x'') = ?10 "
    "AND coalesce(flow, x'') = ?11 AND coalesce(gen, 0) = ?12";

// The columns the row carries past the key, in the read's order
constexpr size_t parkReadCols = 11;
constexpr uint32_t parkReadTypes[parkReadCols] = {
    GEAS_TY_STRING, GEAS_TY_INT, GEAS_TY_UINT, GEAS_TY_INT, GEAS_TY_INT, GEAS_TY_STRING,
    GEAS_TY_STRING, GEAS_TY_STRING, GEAS_TY_STRING, GEAS_TY_STRING, GEAS_TY_INT,
};

// The frame a write binds, the key through the flow
constexpr size_t parkWriteParams = 11;

// ---- the column probe ----

// A malloc arena the probe reads its one row into, freed whole
struct ProbeChunk {
    ProbeChunk* next;
};

uint8_t* probeBytes(void* ctx, uint64_t n) {
    auto** head = static_cast<ProbeChunk**>(ctx);
    if (n > SIZE_MAX - sizeof(ProbeChunk)) return nullptr;
    auto* chunk = static_cast<ProbeChunk*>(malloc(sizeof(ProbeChunk) + static_cast<size_t>(n)));
    if (!chunk) return nullptr;
    chunk->next = *head;
    *head = chunk;
    return reinterpret_cast<uint8_t*>(chunk + 1);
}

void probeFree(ProbeChunk* head) {
    while (head) {
        ProbeChunk* next = head->next;
        free(head);
        head = next;
    }
}

// Whether the park table has the column countSQL counts
GeasStatus hasColumn(void* conn, const char* countSQL, bool& has) {
    has = false;
    ProbeChunk* arena = nullptr;
    GeasStoreAlloc alloc = {probeBytes, &arena};
    static constexpr uint32_t types[1] = {GEAS_TY_INT};
    GeasValue rows;
    memset(static_cast<void*>(&rows), 0, sizeof(rows));
    GeasStatus st = sqliteQuery(conn, countSQL, nullptr, 0, types, 1, &alloc, &rows);
    if (st == GEAS_OK && rows.as.list.len == 1) {
        const auto* row = static_cast<const GeasValue*>(rows.as.list.data);
        has = static_cast<const GeasValue*>(row[0].as.list.data)[0].as.i > 0;
    }
    probeFree(arena);
    return st;
}

// Adds a column the table lacks. Another connection may add it between the
// look and the ALTER, so a failed ALTER looks again before it is answered
GeasStatus addColumn(void* conn, const char* countSQL, const char* alter) {
    bool has = false;
    GeasStatus st = hasColumn(conn, countSQL, has);
    if (st != GEAS_OK || has) return st;
    GeasStatus altered = sqliteExec(conn, alter);
    if (altered == GEAS_OK) return GEAS_OK;
    st = hasColumn(conn, countSQL, has);
    if (st == GEAS_OK && has) return GEAS_OK;
    return altered;
}

// The table made and brought forward: flow, the workflow blob, and gen, the
// write's generation, each added to a table made before it
GeasStatus ensureTable(void* conn) {
    GeasStatus st = sqliteExec(conn, parkDDL);
    if (st != GEAS_OK) return st;
    st = addColumn(conn,
                   "SELECT COUNT(*) FROM pragma_table_info('geas_park') WHERE name = 'flow'",
                   "ALTER TABLE geas_park ADD COLUMN flow BLOB");
    if (st != GEAS_OK) return st;
    return addColumn(conn,
                     "SELECT COUNT(*) FROM pragma_table_info('geas_park') WHERE name = 'gen'",
                     "ALTER TABLE geas_park ADD COLUMN gen INTEGER");
}

GeasValue blobParam(const GeasString& s) {
    GeasValue v;
    memset(static_cast<void*>(&v), 0, sizeof(v));
    v.ty = GEAS_TY_STRING;
    v.as.s = s;
    return v;
}

GeasValue intParam(int64_t i) {
    GeasValue v;
    memset(static_cast<void*>(&v), 0, sizeof(v));
    v.ty = GEAS_TY_INT;
    v.as.i = i;
    return v;
}

void parkParams(const GeasStoreParkRow& row, GeasValue* params) {
    params[0] = blobParam(row.key);
    params[1] = blobParam(row.contract);
    params[2] = intParam(row.version);
    params[3] = intParam(static_cast<int64_t>(row.shape_hash));
    params[4] = intParam(row.state);
    params[5] = intParam(row.signed_at);
    params[6] = blobParam(row.vows);
    params[7] = blobParam(row.latches);
    params[8] = blobParam(row.errs);
    params[9] = blobParam(row.subtxn);
    params[10] = blobParam(row.flow);
}

}  // namespace

// The write, one INSERT OR REPLACE whose generation SQLite draws itself
GeasStatus sqliteParkPut(void* conn, const GeasStoreParkRow* row) {
    GeasStatus st = ensureTable(conn);
    if (st != GEAS_OK) return st;
    GeasValue params[parkWriteParams];
    parkParams(*row, params);
    return sqliteExecParams(conn, parkInsert, params, parkWriteParams, nullptr);
}

// The read, a row from before the generation column reading generation 0
GeasStatus sqliteParkGet(void* conn, const GeasString* key, const GeasStoreAlloc* alloc,
                         GeasStoreParkRow* out, int* isFound) {
    *isFound = 0;
    GeasStatus st = ensureTable(conn);
    if (st != GEAS_OK) return st;
    GeasValue kv = blobParam(*key);
    GeasValue rows;
    memset(static_cast<void*>(&rows), 0, sizeof(rows));
    st = sqliteQuery(conn, parkSelect, &kv, 1, parkReadTypes, parkReadCols, alloc, &rows);
    if (st != GEAS_OK || rows.as.list.len == 0) return st;
    const auto* rec = static_cast<const GeasValue*>(rows.as.list.data);
    const auto* f = static_cast<const GeasValue*>(rec[0].as.list.data);
    *out = GeasStoreParkRow{
        .key = *key, .contract = f[0].as.s, .version = f[1].as.i,
        .shape_hash = f[2].as.u, .state = f[3].as.i, .signed_at = f[4].as.i,
        .vows = f[5].as.s, .latches = f[6].as.s, .errs = f[7].as.s,
        .subtxn = f[8].as.s, .flow = f[9].as.s, .gen = f[10].as.i,
    };
    *isFound = 1;
    return GEAS_OK;
}

// The claim's take: one DELETE matching every column and the generation, an
// old row's NULL blobs and absent generation read through coalesce
GeasStatus sqliteParkTake(void* conn, const GeasStoreParkRow* expected, int* isTaken) {
    *isTaken = 0;
    GeasValue params[parkWriteParams + 1];
    parkParams(*expected, params);
    params[parkWriteParams] = intParam(expected->gen);
    uint64_t affected = 0;
    GeasStatus st = sqliteExecParams(conn, parkDelete, params, parkWriteParams + 1, &affected);
    if (st == GEAS_OK) *isTaken = affected == 1;
    return st;
}

}  // namespace geas::rt
