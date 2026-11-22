/* store_internal.h: what the store units share. store.c is the SQLite core,
 * the one unit that binds and steps statements; storesqlite.c builds the
 * keyed row and park row entries of the built in backend on that core; and
 * storeseam.c is the seam itself, the GeasStore handle every geas_store_*
 * call dispatches through, the dsn routing, and the scheme table a runtime
 * keeps. Nothing here is ABI and every function is hidden from the shared
 * library's export table. */

#ifndef GEAS_STORE_INTERNAL_H
#define GEAS_STORE_INTERNAL_H

#include <geas/geas_store.h>

#define GEAS_STORE_INTERNAL __attribute__((visibility("hidden")))

/* One connection: the backend's table as the runtime copied it, zero past
 * the size the backend filled in, and the conn its open returned */
struct GeasStore {
    GeasStoreBackend backend;
    void*            conn;
};

/* One registered scheme, the name, the table copied in, and the user
 * pointer every open hands back */
typedef struct GeasStoreScheme {
    char             name[GEAS_STORE_SCHEME_MAX + 1];
    GeasStoreBackend backend;
    void*            user;
} GeasStoreScheme;

/* ---- the SQLite core, store.c ---- */

GEAS_STORE_INTERNAL GeasStatus geas_sqlite_open(void* user, const char* target, void** conn_out);
GEAS_STORE_INTERNAL void geas_sqlite_close(void* conn);
GEAS_STORE_INTERNAL GeasStatus geas_sqlite_exec(void* conn, const char* sql);
GEAS_STORE_INTERNAL GeasStatus geas_sqlite_exec_params(void* conn, const char* sql,
                                                       const GeasValue* params,
                                                       size_t nparams, uint64_t* affected);
GEAS_STORE_INTERNAL GeasStatus geas_sqlite_query(void* conn, const char* sql,
                                                 const GeasValue* params, size_t nparams,
                                                 const uint32_t* col_types, size_t ncols,
                                                 const GeasStoreAlloc* alloc,
                                                 GeasValue* rows_out);
GEAS_STORE_INTERNAL GeasStatus geas_sqlite_reconcile(void* conn, const GeasSchemaDesc* schema);
GEAS_STORE_INTERNAL GeasStatus geas_sqlite_begin(void* conn);
GEAS_STORE_INTERNAL GeasStatus geas_sqlite_commit(void* conn);
GEAS_STORE_INTERNAL GeasStatus geas_sqlite_rollback(void* conn);
GEAS_STORE_INTERNAL const char* geas_sqlite_error(void* conn);
GEAS_STORE_INTERNAL void* geas_sqlite_native(void* conn);

/* ---- the scheme table, storeseam.c ---- */

/* Builds and frees a runtime's scheme table and the leaf lock over it */
GEAS_STORE_INTERNAL int geas_store_schemes_init(GeasRuntime* rt);
GEAS_STORE_INTERNAL void geas_store_schemes_free(GeasRuntime* rt);

#endif /* GEAS_STORE_INTERNAL_H */
