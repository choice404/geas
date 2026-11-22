/* geas_store.h: the store driver, a library first and a schema second. A driver behind this surface opens one connection to one database,
 * runs SQL with positionally bound parameters, and hands result rows back as
 * ordinary GeasValues, and it does all of that without ever naming a contract.
 * docs/database.md pins the model: the backend sits behind open, exec, query,
 * begin, commit, rollback, and close, and the runtime speaks to a database
 * through those and never through a driver's own types. The calls below are
 * that surface, and every one of them dispatches through a GeasStoreBackend,
 * the backend vtable at the end of this header. The vendored SQLite is the
 * built in backend; a host registers any other under a scheme name, and a
 * dsn spelled "scheme:rest" reaches it. The runtime's own store calls and its
 * park table sit on the same vtable; no emitted module calls it, and it is
 * outside the frozen surface, so it grows at its tail, see the Stability and
 * Store backends sections of docs/abi.md.
 *
 * The type map is docs/database.md's, and it is the whole of what a store may
 * hold. Int and UInt cross as a 64 bit integer, a UInt by its bit pattern so
 * the high bit survives a backend that only knows signed; Float is REAL; Bool,
 * Byte, and Char are integers of their declared width; String is raw bytes,
 * bound and read as a blob so a byte is a byte the way the ABI already swears,
 * though the column it lands in is declared TEXT. A non scalar parameter or a
 * non scalar result column is GEAS_ERR_TYPE, because a row is flat and a store
 * is not the place to hide a nested value. A backend that cannot do what it
 * was told, an open that will not open, a statement that will not prepare, a
 * commit a constraint refused, is GEAS_ERR_STORE, the store layer's one new
 * status and deliberately narrow: it is the store failing the runtime, never
 * the contract failing its business. */

#ifndef GEAS_STORE_H
#define GEAS_STORE_H

#include "geas.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Rows and their string bytes allocate through this hook, so the driver never
 * names a GeasContract. The driver's own tests pass a plain arena; the runtime
 * wraps geas_bytes on the signing instance, the same seam the wire codec kept over its owner. A NULL
 * return means out of memory and stops the read with GEAS_ERR_OOM. */
typedef struct GeasStoreAlloc {
    uint8_t* (*bytes)(void* ctx, uint64_t n);
    void* ctx;
} GeasStoreAlloc;

/* One connection to one database, opaque to every caller. The reference
 * driver holds a SQLite handle behind it; a foreign caller includes this
 * header and never sees the backend's own types. */
typedef struct GeasStore GeasStore;

/* Opens a connection to dsn, a "file:path" URI or a bare path the backend
 * understands, and returns it through out. A dsn that will not parse or a
 * database that will not open is GEAS_ERR_STORE and out is left NULL. The
 * connection lives until geas_store_close. This call knows no runtime, so
 * it reaches the built in SQLite backend only: a dsn led by "sqlite:" opens
 * what follows the prefix, and every other dsn opens whole, the way it
 * always has. geas_store_open_rt below reaches the registered backends. */
GeasStatus geas_store_open(const char* dsn, GeasStore** out);

/* Closes the connection and frees the handle. NULL is a no op. Any open
 * transaction is the backend's to roll back at close; a caller that wants a
 * commit issues it first. */
void geas_store_close(GeasStore* s);

/* Runs one parameterless statement, the DDL and control path: CREATE TABLE,
 * BEGIN, and their kind. SQL the backend rejects, for a syntax error or a
 * constraint it refused, is GEAS_ERR_STORE. */
GeasStatus geas_store_exec(GeasStore* s, const char* sql);

/* Runs one statement with nparams positional parameters bound in order, never
 * concatenated into the text, so a string holding '; drop table is a string
 * and nothing else. affected, when non NULL, receives the row count the
 * statement changed, the backend's own tally. A parameter count that
 * disagrees with the statement's placeholders, or SQL the backend rejects, is
 * GEAS_ERR_STORE; a non scalar parameter value is GEAS_ERR_TYPE. */
GeasStatus geas_store_exec_params(GeasStore* s, const char* sql,
                                const GeasValue* params, size_t nparams,
                                uint64_t* affected /*nullable*/);

/* Runs a query and materializes its result set. Each result row becomes an
 * GEAS_TY_RECORD whose ncols fields carry the columns in declaration order,
 * each field typed by col_types[i], and every row rides one GEAS_TY_LIST of
 * records placed in *rows_out. col_names, when non NULL, names the columns for
 * a caller that wants them; the positional record repr the ABI pins carries no
 * names of its own, so the driver takes the array for its caller and does not
 * fold it into the value. Every field, its string bytes, and the row backbone are
 * allocated through alloc, so the whole result set is the caller's to own and
 * free the way the alloc's owner frees everything.
 *
 * The parameters bind exactly as geas_store_exec_params binds them. A col_types
 * entry that is not a scalar, or a declared ncols that disagrees with the
 * statement's column count, is GEAS_ERR_TYPE; a backend failure mid query is
 * GEAS_ERR_STORE; an allocation the alloc refuses is GEAS_ERR_OOM. On any error
 * *rows_out is left zeroed and whatever the alloc already handed out stays with
 * the alloc's owner, the one walk reclaim rule the wire codec kept. */
GeasStatus geas_store_query(GeasStore* s, const char* sql,
                          const GeasValue* params, size_t nparams,
                          const uint32_t* col_types,
                          const GeasString* col_names /*nullable*/, size_t ncols,
                          const GeasStoreAlloc* alloc, GeasValue* rows_out);

/* Reconciles a schema with the live database on this connection: an absent
 * table is created to match the schema exactly, one CREATE TABLE from the
 * declared shape with the first column as the primary key, so a fresh database
 * is a working one; a present table is validated column for column, name and
 * declared storage type in declaration order, and a divergence is GEAS_ERR_TYPE.
 * An empty schema or one whose column type is not a scalar is GEAS_ERR_TYPE; a
 * backend failure is GEAS_ERR_STORE. No ALTER is ever issued: reconcile is
 * create or validate, never migrate, which is v1's whole schema defense. */
GeasStatus geas_store_reconcile(GeasStore* s, const GeasSchemaDesc* schema);

/* The transaction primitives. The runtime drives them from a transactional
 * subcontract's fate: begin as the episode opens, commit or rollback as it
 * closes. A
 * begin over an already open transaction, or a commit or rollback with none
 * open, is the backend's to answer, and its refusal is GEAS_ERR_STORE. A commit
 * a constraint blocks is GEAS_ERR_STORE too, the store failing the runtime. */
GeasStatus geas_store_begin(GeasStore* s);
GeasStatus geas_store_commit(GeasStore* s);
GeasStatus geas_store_rollback(GeasStore* s);


/* ---- the backend seam ---- */

/* One park row, the columns of docs/abi.md's park table as a backend stores
 * them. Every blob is opaque to the backend: it stores the bytes it was
 * handed and hands the same bytes back. version and gen are 64 bit signed,
 * shape_hash the 64 bit pattern. On a read every byte a blob points at was
 * allocated through the caller's GeasStoreAlloc. */
typedef struct GeasStoreParkRow {
    GeasString key;
    GeasString contract;
    int64_t    version;
    uint64_t   shape_hash;
    int64_t    state;
    int64_t    signed_at;
    GeasString vows;
    GeasString latches;
    GeasString errs;
    GeasString subtxn;
    GeasString flow;
    int64_t    gen;
} GeasStoreParkRow;

/* A store backend, one table of entries the runtime calls with the conn its
 * own open returned. size is the first field and counts the bytes the
 * backend filled in, sizeof(GeasStoreBackend) as the backend was compiled;
 * the table grows only at its tail, and an entry past size reads as absent.
 *
 * open, close, and the three park entries are required; every other entry
 * may be NULL, and a call that reaches a NULL entry answers GEAS_ERR_STORE
 * without touching the backend. A backend that answers a call with anything
 * but GEAS_OK reports a GEAS_* status, GEAS_ERR_STORE for the store failing
 * at what it was told; the runtime hands that status on exactly as it hands
 * on the SQLite backend's, see docs/abi.md for the full map.
 *
 * The park entries are structured, so a backend that is no database at all,
 * a key value store, can carry the park row:
 *   park_put writes row under row->key, replacing any row there, and gives
 *     the write a fresh odd generation of its own choosing, ignoring
 *     row->gen.
 *   park_get reads the row under key into *out, its blobs allocated through
 *     alloc, and sets *is_found; no row is GEAS_OK with *is_found 0.
 *   park_take deletes the row under expected->key only when every column,
 *     the generation among them, equals expected's, and sets *is_taken to
 *     whether it did, one atomic compare and delete against every other
 *     connection to the same store.
 * The keyed row entries are structured too: reconcile creates or validates
 * a schema's table, row_find reads the row whose first column equals key
 * into *row_out as a GEAS_TY_RECORD allocated through alloc and sets
 * *is_found, row_insert writes a new row (an existing key is
 * GEAS_ERR_STORE), row_update replaces the row under key and row_delete
 * removes it, both GEAS_OK when no row matches. cols is the schema's ncols
 * values in declaration order. begin, commit, and rollback bracket the
 * keyed row writes on one connection.
 *
 * exec, exec_params, and query take SQL, the subset docs/abi.md lists, and
 * carry the predicate, ordered, and aggregate forms of the Store surface; a
 * backend that leaves them NULL refuses those forms with GEAS_ERR_STORE.
 * error answers the backend's last error text on conn, or NULL. native
 * answers the backend's own handle for conn, the sqlite3* for the built in
 * backend, or NULL. */
typedef struct GeasStoreBackend {
    uint32_t size;
    GeasStatus (*open)(void* user, const char* target, void** conn_out);
    void (*close)(void* conn);
    GeasStatus (*park_put)(void* conn, const GeasStoreParkRow* row);
    GeasStatus (*park_get)(void* conn, const GeasString* key, const GeasStoreAlloc* alloc,
                           GeasStoreParkRow* out, int* is_found);
    GeasStatus (*park_take)(void* conn, const GeasStoreParkRow* expected, int* is_taken);
    GeasStatus (*begin)(void* conn);
    GeasStatus (*commit)(void* conn);
    GeasStatus (*rollback)(void* conn);
    GeasStatus (*reconcile)(void* conn, const GeasSchemaDesc* schema);
    GeasStatus (*row_find)(void* conn, const GeasSchemaDesc* schema, const GeasValue* key,
                           const GeasStoreAlloc* alloc, GeasValue* row_out, int* is_found);
    GeasStatus (*row_insert)(void* conn, const GeasSchemaDesc* schema, const GeasValue* cols);
    GeasStatus (*row_update)(void* conn, const GeasSchemaDesc* schema, const GeasValue* key,
                             const GeasValue* cols);
    GeasStatus (*row_delete)(void* conn, const GeasSchemaDesc* schema, const GeasValue* key);
    GeasStatus (*exec)(void* conn, const char* sql);
    GeasStatus (*exec_params)(void* conn, const char* sql, const GeasValue* params,
                              size_t nparams, uint64_t* affected);
    GeasStatus (*query)(void* conn, const char* sql, const GeasValue* params, size_t nparams,
                        const uint32_t* col_types, size_t ncols, const GeasStoreAlloc* alloc,
                        GeasValue* rows_out);
    const char* (*error)(void* conn);
    void* (*native)(void* conn);
} GeasStoreBackend;

/* The size of the first version of the table, the least size a
 * registration accepts */
#define GEAS_STORE_BACKEND_V1_SIZE \
    ((uint32_t)(offsetof(GeasStoreBackend, native) + sizeof(void*)))

/* The longest scheme name a registration accepts */
#define GEAS_STORE_SCHEME_MAX 32

/* Registers backend under scheme on rt, so a dsn "scheme:rest" opened
 * through rt reaches backend->open(user, "rest", ...). The table is copied;
 * user is the backend's and must outlive rt. A scheme is a lowercase ascii
 * letter followed by lowercase letters, digits, '+', '-', or '.', at most
 * GEAS_STORE_SCHEME_MAX bytes; "sqlite" and "file" belong to the built in
 * backend. Any thread may register before geas_runtime_freeze, and a
 * registration races safely with opens on other threads; a registered
 * scheme stays for the life of rt.
 *
 * NULL rt, scheme, or backend, or a required entry left NULL, is
 * GEAS_ERR_TYPE; a size below GEAS_STORE_BACKEND_V1_SIZE is
 * GEAS_ERR_VERSION; a malformed, reserved, or already registered scheme is
 * GEAS_ERR_NAME; a frozen runtime is GEAS_ERR_STATE. */
GeasStatus geas_store_register_backend(GeasRuntime* rt, const char* scheme,
                                       const GeasStoreBackend* backend, void* user);

/* Opens dsn through rt's registered backends: a dsn whose text before its
 * first ':' is a registered scheme opens through that backend with the rest,
 * and every other dsn opens exactly as geas_store_open opens it. The runtime
 * opens every store it uses, the dsn vow, a park, a resume, and a claim,
 * through this call. */
GeasStatus geas_store_open_rt(GeasRuntime* rt, const char* dsn, GeasStore** out);

/* The built in SQLite backend's table, so a host can register a backend
 * that wraps it, to count, trace, or refuse its calls. Its open takes NULL
 * for user. */
const GeasStoreBackend* geas_store_sqlite_backend(void);

/* The backend's own handle for the connection, the sqlite3* behind a
 * connection the built in backend opened, or NULL when the backend gives
 * none. The handle stays the connection's: close it only through
 * geas_store_close. */
void* geas_store_native(GeasStore* s);

/* The backend's last error text on the connection, valid until the next
 * call on it, or NULL. */
const char* geas_store_error(GeasStore* s);

/* The park row and keyed row entries as calls on a connection, each
 * dispatching to the backend entry of the same name. A NULL argument is
 * GEAS_ERR_TYPE, as is a key that is not a string on the park calls. */
GeasStatus geas_store_park_put(GeasStore* s, const GeasStoreParkRow* row);
GeasStatus geas_store_park_get(GeasStore* s, const GeasString* key, const GeasStoreAlloc* alloc,
                               GeasStoreParkRow* out, int* is_found);
GeasStatus geas_store_park_take(GeasStore* s, const GeasStoreParkRow* expected, int* is_taken);
GeasStatus geas_store_row_find(GeasStore* s, const GeasSchemaDesc* schema, const GeasValue* key,
                               const GeasStoreAlloc* alloc, GeasValue* row_out, int* is_found);
GeasStatus geas_store_row_insert(GeasStore* s, const GeasSchemaDesc* schema,
                                 const GeasValue* cols);
GeasStatus geas_store_row_update(GeasStore* s, const GeasSchemaDesc* schema,
                                 const GeasValue* key, const GeasValue* cols);
GeasStatus geas_store_row_delete(GeasStore* s, const GeasSchemaDesc* schema,
                                 const GeasValue* key);

#ifdef __cplusplus
}
#endif

#endif /* GEAS_STORE_H */
