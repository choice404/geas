// The store: the backend seam every store call dispatches through, the
// built in SQLite backend behind it, the park row, and the store half of
// every Store call an instance makes. The store's own files are this header,
// storeseam.cpp (the seam, the scheme table, and the store side of sign),
// storecalls.cpp (the calls on a connection), storecore.cpp (the SQLite
// core that binds and steps statements), storeschema.cpp (the reconcile),
// storesqlite.cpp (the keyed rows and the backend table), storepark.cpp (the
// park table), storesql.cpp (the SQL text of the predicate forms),
// storeops.cpp and storeagg.cpp (the instance's Store calls, sharing
// storeinst.hpp), and
// abi_store.cpp (the geas_store_* symbols on a connection).
//
// A connection belongs to one instance and is touched only under that
// instance's lock; the scheme table rides the runtime under a leaf lock of
// its own
#pragma once

#include <geas/geas.h>
#include <geas/geas_store.h>

#include <cstddef>
#include <cstdint>

#include "buf.hpp"
#include "status.hpp"
#include "sync.hpp"

// One connection: the backend's table as the runtime copied it, zero past
// the size the backend filled in, and the conn its open returned
struct GeasStore {
    GeasStoreBackend backend;
    void* conn;
};

namespace geas::rt {

// ---- the scheme table ----

// One registered scheme: the name, the table copied in, and the user pointer
// every open hands back
struct StoreScheme {
    char name[GEAS_STORE_SCHEME_MAX + 1];
    GeasStoreBackend backend;
    void* user;
};

// A runtime's registered schemes under a leaf lock, all zero until
// storeSchemesInit. The core keeps one as a field of GeasRuntime, inits it
// in runtimeCreate, and frees it in runtimeFree
struct StoreSchemes {
    Mutex mu;
    Buf<StoreScheme> entries;
};

Status storeSchemesInit(StoreSchemes& schemes);
void storeSchemesFree(StoreSchemes& schemes);

// The scheme table of rt. TODO: the core defines this as &rt.schemes once
// the field lands; until then storeseam.cpp answers a weak definition over a
// table of its own keyed by the runtime's address
StoreSchemes* runtimeSchemes(GeasRuntime& rt);

// ---- the seam, storeseam.cpp ----

// Registers backend under scheme past the shim's NULL checks: VERSION on a
// short table, TYPE on a missing required entry, NAME on a bad, reserved, or
// taken scheme, STATE once rt is frozen
Status storeRegister(GeasRuntime& rt, const char* scheme, const GeasStoreBackend& backend,
                     void* user);

// Opens dsn on the built in SQLite backend, a "sqlite:" prefix read off,
// geas_store_open. *out is nullptr on any failure; a NULL dsn is Store
Status storeOpenSQLite(const char* dsn, GeasStore** out);

// Opens dsn through rt's registered schemes, SQLite for every other dsn,
// geas_store_open_rt and every store the runtime opens on its own
Status storeOpen(GeasRuntime& rt, const char* dsn, GeasStore** out);
void storeClose(GeasStore* s);

// The entries on a connection, each the backend's answer or Store for an
// entry the backend left NULL. s is non null
Status storeExec(GeasStore& s, const char* sql);
Status storeExecParams(GeasStore& s, const char* sql, const GeasValue* params, size_t nparams,
                       uint64_t* affected);
Status storeQuery(GeasStore& s, const char* sql, const GeasValue* params, size_t nparams,
                  const uint32_t* colTypes, size_t ncols, const GeasStoreAlloc* alloc,
                  GeasValue& rowsOut);
Status storeReconcile(GeasStore& s, const GeasSchemaDesc* schema);
Status storeBegin(GeasStore& s);
Status storeCommit(GeasStore& s);
Status storeRollback(GeasStore& s);

// The park row entries, required on every backend. A get zeroes out and
// isFound first, a take isTaken
Status storeParkPut(GeasStore& s, const GeasStoreParkRow& row);
Status storeParkGet(GeasStore& s, const GeasString& key, const GeasStoreAlloc& alloc,
                    GeasStoreParkRow& out, int& isFound);
Status storeParkTake(GeasStore& s, const GeasStoreParkRow& expected, int& isTaken);

// The keyed rows. schema must pass schemaUsable, which the shims check
bool schemaUsable(const GeasSchemaDesc* schema);
Status storeRowFind(GeasStore& s, const GeasSchemaDesc& schema, const GeasValue& key,
                    const GeasStoreAlloc& alloc, GeasValue& rowOut, int& isFound);
Status storeRowInsert(GeasStore& s, const GeasSchemaDesc& schema, const GeasValue* cols);
Status storeRowUpdate(GeasStore& s, const GeasSchemaDesc& schema, const GeasValue& key,
                      const GeasValue* cols);
Status storeRowDelete(GeasStore& s, const GeasSchemaDesc& schema, const GeasValue& key);

void* storeNative(GeasStore& s);
const char* storeError(GeasStore& s);

// ---- the built in SQLite backend ----

// The core, storecore.cpp and storeschema.cpp, each with the signature of
// its GeasStoreBackend entry
GeasStatus sqliteOpen(void* user, const char* target, void** connOut);
void sqliteClose(void* conn);
GeasStatus sqliteExec(void* conn, const char* sql);
GeasStatus sqliteExecParams(void* conn, const char* sql, const GeasValue* params,
                            size_t nparams, uint64_t* affected);
GeasStatus sqliteQuery(void* conn, const char* sql, const GeasValue* params, size_t nparams,
                       const uint32_t* colTypes, size_t ncols, const GeasStoreAlloc* alloc,
                       GeasValue* rowsOut);
GeasStatus sqliteReconcile(void* conn, const GeasSchemaDesc* schema);
GeasStatus sqliteBegin(void* conn);
GeasStatus sqliteCommit(void* conn);
GeasStatus sqliteRollback(void* conn);
const char* sqliteError(void* conn);
void* sqliteNative(void* conn);

// The park entries, storepark.cpp
GeasStatus sqliteParkPut(void* conn, const GeasStoreParkRow* row);
GeasStatus sqliteParkGet(void* conn, const GeasString* key, const GeasStoreAlloc* alloc,
                         GeasStoreParkRow* out, int* isFound);
GeasStatus sqliteParkTake(void* conn, const GeasStoreParkRow* expected, int* isTaken);

// The built in table, storesqlite.cpp
const GeasStoreBackend& sqliteBackend();

// ---- SQL text ----

// A growable NUL terminated text over malloc. A failed growth sticks, so a
// builder appends freely and checks once at the end through text()
class SqlText {
public:
    void add(const char* s);
    void addUint(uint64_t n);
    // The text so far, nullptr after an allocation failed
    const char* text();
    void freeAll();

private:
    Buf<char> buf_;
    bool isFailed_ = false;
};

// The statements of the predicate forms, storesql.cpp, every one the exact
// text docs/abi.md lists. Terms are checked against the schema first; a
// group form reads its terms in group order
inline constexpr uint32_t storeNoOrder = GEAS_STORE_NO_ORDER;

void sqlSelectEq(SqlText& q, const GeasSchemaDesc& s, uint32_t col);
void sqlSelectWhere(SqlText& q, const GeasSchemaDesc& s, const GeasStoreTerm* terms,
                    uint32_t nterms);
void sqlCountWhere(SqlText& q, const GeasSchemaDesc& s, const GeasStoreTerm* terms,
                   uint32_t nterms);
void sqlSumWhere(SqlText& q, const GeasSchemaDesc& s, uint32_t sumCol,
                 const GeasStoreTerm* terms, uint32_t nterms);
void sqlSelectOrdered(SqlText& q, const GeasSchemaDesc& s, const GeasStoreTerm* terms,
                      uint32_t nterms, uint32_t orderCol, uint32_t orderDesc, bool isBounded);
void sqlSelectAny(SqlText& q, const GeasSchemaDesc& s, const GeasStoreTerm* terms,
                  const uint32_t* groupLens, uint32_t ngroups, uint32_t orderCol,
                  uint32_t orderDesc, bool isBounded);
void sqlCountAny(SqlText& q, const GeasSchemaDesc& s, const GeasStoreTerm* terms,
                 const uint32_t* groupLens, uint32_t ngroups);
void sqlSumAny(SqlText& q, const GeasSchemaDesc& s, uint32_t sumCol, const GeasStoreTerm* terms,
               const uint32_t* groupLens, uint32_t ngroups);
void sqlExtremeAny(SqlText& q, const GeasSchemaDesc& s, uint32_t aggCol, uint32_t isDesc,
                   const GeasStoreTerm* terms, const uint32_t* groupLens, uint32_t ngroups);
void sqlAvgAny(SqlText& q, const GeasSchemaDesc& s, uint32_t aggCol, const GeasStoreTerm* terms,
               const uint32_t* groupLens, uint32_t ngroups);

// The keyed statements the SQLite backend runs, storesql.cpp
void sqlRowSelect(SqlText& q, const GeasSchemaDesc& s);
void sqlRowInsert(SqlText& q, const GeasSchemaDesc& s);
void sqlRowUpdate(SqlText& q, const GeasSchemaDesc& s);
void sqlRowDelete(SqlText& q, const GeasSchemaDesc& s);

// ---- the instance's side ----

// The alloc that lands rows on an instance heap
GeasStoreAlloc instanceAlloc(GeasContract* c);

// Whether schema is one of the schemas of the descriptor d, the only ones a
// sign reconciled, so any other pointer is refused before it is read
bool schemaOwned(const GeasContractDesc* d, const GeasSchemaDesc* schema);

// The store half of sign: a descriptor with a schema opens the store its dsn
// vow names through rt and reconciles every schema, *out the connection; no
// schema leaves *out nullptr. UNBOUND for an absent or non String dsn vow,
// the open's and the reconcile's status otherwise, nothing left open on a
// failure. vowVals holds d's vows in order, nullptr when none bound
Status storeSignOpen(GeasRuntime& rt, const GeasContractDesc& d, const GeasValue* vowVals,
                     GeasStore** out);

// The store half of every geas_store_* call whose ctx is an instance. The
// core's shim answers TYPE for a NULL c, takes the instance lock, reads the
// instance's connection under it, and calls the half with it, nullptr when
// the instance has none. Each half then runs the C runtime's checks in its
// order: the NULL pointers, schemaOwned, out zeroed, the arguments, and
// Store with no connection, and lands Ok(value) on the instance heap
Status storeFind(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                 const GeasValue* key, GeasValue* out);
Status storeQueryEq(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema, uint32_t col,
                    const GeasValue* value, GeasValue* out);
Status storeQueryWhere(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                       const GeasStoreTerm* terms, uint32_t nterms, GeasValue* out);
Status storeQueryOrdered(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                         const GeasStoreTerm* terms, uint32_t nterms, uint32_t orderCol,
                         uint32_t orderDesc, GeasValue* out);
Status storeQueryPage(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                      const GeasStoreTerm* terms, uint32_t nterms, uint32_t orderCol,
                      uint32_t orderDesc, const GeasValue* limit, GeasValue* out);
Status storeCountWhere(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                       const GeasStoreTerm* terms, uint32_t nterms, GeasValue* out);
Status storeSumWhere(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                     uint32_t sumCol, const GeasStoreTerm* terms, uint32_t nterms,
                     GeasValue* out);
Status storeSelect(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                   const GeasStoreTerm* terms, const uint32_t* groupLens, uint32_t ngroups,
                   uint32_t orderCol, uint32_t orderDesc, const GeasValue* limit,
                   GeasValue* out);
Status storeCountAny(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                     const GeasStoreTerm* terms, const uint32_t* groupLens, uint32_t ngroups,
                     GeasValue* out);
Status storeSumAny(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema, uint32_t sumCol,
                   const GeasStoreTerm* terms, const uint32_t* groupLens, uint32_t ngroups,
                   GeasValue* out);
Status storeAggAny(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema, uint32_t agg,
                   uint32_t aggCol, const GeasStoreTerm* terms, const uint32_t* groupLens,
                   uint32_t ngroups, GeasValue* out);
Status storeInsert(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                   const GeasValue* row, GeasValue* out);
Status storeUpdate(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                   const GeasValue* key, const GeasValue* row, GeasValue* out);
Status storeDelete(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                   const GeasValue* key, GeasValue* out);

}  // namespace geas::rt
