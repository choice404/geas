/* store_fault.h: a store backend that wraps another and fails one call on
 * purpose. A FaultStore counts every call of each kind it passes through,
 * and when the count of the armed kind reaches the armed number that call
 * answers GEAS_ERR_STORE without reaching the backend underneath, exactly
 * what a backend that failed at the job would answer. Wrapped around the
 * built in SQLite table or the memory backend, it lets a gate fail a park
 * write in the middle of a course, a claim's take, a begin, a commit, or a
 * rollback, and watch the runtime answer the way it answers SQLite's own
 * failures. A hook can also run just before a take reaches the backend, the
 * window a rewrite of the row races a claim in.
 *
 * Everything is static, each gate takes its own copy. */

#ifndef GEAS_TEST_STORE_FAULT_H
#define GEAS_TEST_STORE_FAULT_H

#include <geas/geas_store.h>

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

enum {
    FAULT_OPEN = 0,
    FAULT_PARK_PUT,
    FAULT_PARK_GET,
    FAULT_PARK_TAKE,
    FAULT_BEGIN,
    FAULT_COMMIT,
    FAULT_ROLLBACK,
    FAULT_ROW,
    FAULT_KINDS
};

typedef struct FaultStore {
    const GeasStoreBackend* inner;
    void*                   inner_user;
    atomic_int              calls[FAULT_KINDS];
    atomic_int              armed_kind;   /* -1 when nothing is armed */
    atomic_int              armed_at;     /* the call of that kind that fails */
    atomic_int              failed;       /* how many calls were failed */
    void                  (*before_take)(void* user);
    void*                   before_take_user;
} FaultStore;

typedef struct FaultConn {
    FaultStore* f;
    void*       inner;
} FaultConn;

/* Counts one call of kind, 1 when it is the armed one and must fail */
static int fault_hit(FaultStore* f, int kind) {
    int n = atomic_fetch_add(&f->calls[kind], 1) + 1;
    if (atomic_load(&f->armed_kind) != kind || atomic_load(&f->armed_at) != n) return 0;
    atomic_fetch_add(&f->failed, 1);
    return 1;
}

__attribute__((unused)) static void fault_init(FaultStore* f, const GeasStoreBackend* inner,
                                               void* inner_user) {
    memset(f, 0, sizeof(*f));
    f->inner = inner;
    f->inner_user = inner_user;
    atomic_store(&f->armed_kind, -1);
}

/* Arms the nth call of kind from now on to fail, counts reset */
__attribute__((unused)) static void fault_arm(FaultStore* f, int kind, int nth) {
    for (int k = 0; k < FAULT_KINDS; k++) atomic_store(&f->calls[k], 0);
    atomic_store(&f->failed, 0);
    atomic_store(&f->armed_at, nth);
    atomic_store(&f->armed_kind, kind);
}

__attribute__((unused)) static void fault_disarm(FaultStore* f) {
    atomic_store(&f->armed_kind, -1);
}

static GeasStatus fault_open(void* user, const char* target, void** conn_out) {
    FaultStore* f = (FaultStore*)user;
    if (fault_hit(f, FAULT_OPEN)) return GEAS_ERR_STORE;
    FaultConn* c = (FaultConn*)calloc(1, sizeof(FaultConn));
    if (!c) return GEAS_ERR_OOM;
    c->f = f;
    GeasStatus st = f->inner->open(f->inner_user, target, &c->inner);
    if (st != GEAS_OK) {
        free(c);
        return st;
    }
    *conn_out = c;
    return GEAS_OK;
}

static void fault_close(void* conn) {
    FaultConn* c = (FaultConn*)conn;
    c->f->inner->close(c->inner);
    free(c);
}

static GeasStatus fault_park_put(void* conn, const GeasStoreParkRow* row) {
    FaultConn* c = (FaultConn*)conn;
    if (fault_hit(c->f, FAULT_PARK_PUT)) return GEAS_ERR_STORE;
    return c->f->inner->park_put(c->inner, row);
}

static GeasStatus fault_park_get(void* conn, const GeasString* key, const GeasStoreAlloc* alloc,
                                 GeasStoreParkRow* out, int* is_found) {
    FaultConn* c = (FaultConn*)conn;
    if (fault_hit(c->f, FAULT_PARK_GET)) return GEAS_ERR_STORE;
    return c->f->inner->park_get(c->inner, key, alloc, out, is_found);
}

static GeasStatus fault_park_take(void* conn, const GeasStoreParkRow* expected, int* is_taken) {
    FaultConn* c = (FaultConn*)conn;
    if (c->f->before_take) c->f->before_take(c->f->before_take_user);
    if (fault_hit(c->f, FAULT_PARK_TAKE)) return GEAS_ERR_STORE;
    return c->f->inner->park_take(c->inner, expected, is_taken);
}

static GeasStatus fault_begin(void* conn) {
    FaultConn* c = (FaultConn*)conn;
    if (fault_hit(c->f, FAULT_BEGIN)) return GEAS_ERR_STORE;
    return c->f->inner->begin(c->inner);
}

static GeasStatus fault_commit(void* conn) {
    FaultConn* c = (FaultConn*)conn;
    if (fault_hit(c->f, FAULT_COMMIT)) return GEAS_ERR_STORE;
    return c->f->inner->commit(c->inner);
}

static GeasStatus fault_rollback(void* conn) {
    FaultConn* c = (FaultConn*)conn;
    if (fault_hit(c->f, FAULT_ROLLBACK)) return GEAS_ERR_STORE;
    return c->f->inner->rollback(c->inner);
}

static GeasStatus fault_reconcile(void* conn, const GeasSchemaDesc* schema) {
    FaultConn* c = (FaultConn*)conn;
    return c->f->inner->reconcile(c->inner, schema);
}

static GeasStatus fault_row_find(void* conn, const GeasSchemaDesc* schema, const GeasValue* key,
                                 const GeasStoreAlloc* alloc, GeasValue* row_out, int* is_found) {
    FaultConn* c = (FaultConn*)conn;
    if (fault_hit(c->f, FAULT_ROW)) return GEAS_ERR_STORE;
    return c->f->inner->row_find(c->inner, schema, key, alloc, row_out, is_found);
}

static GeasStatus fault_row_insert(void* conn, const GeasSchemaDesc* schema,
                                   const GeasValue* cols) {
    FaultConn* c = (FaultConn*)conn;
    if (fault_hit(c->f, FAULT_ROW)) return GEAS_ERR_STORE;
    return c->f->inner->row_insert(c->inner, schema, cols);
}

static GeasStatus fault_row_update(void* conn, const GeasSchemaDesc* schema,
                                   const GeasValue* key, const GeasValue* cols) {
    FaultConn* c = (FaultConn*)conn;
    if (fault_hit(c->f, FAULT_ROW)) return GEAS_ERR_STORE;
    return c->f->inner->row_update(c->inner, schema, key, cols);
}

static GeasStatus fault_row_delete(void* conn, const GeasSchemaDesc* schema,
                                   const GeasValue* key) {
    FaultConn* c = (FaultConn*)conn;
    if (fault_hit(c->f, FAULT_ROW)) return GEAS_ERR_STORE;
    return c->f->inner->row_delete(c->inner, schema, key);
}

static const char* fault_error(void* conn) {
    FaultConn* c = (FaultConn*)conn;
    return c->f->inner->error ? c->f->inner->error(c->inner) : NULL;
}

static void* fault_native(void* conn) {
    FaultConn* c = (FaultConn*)conn;
    return c->f->inner->native ? c->f->inner->native(c->inner) : NULL;
}

/* The wrapping table. The SQL entries are left out, the gates that wrap
 * drive only what both backends under them carry */
static const GeasStoreBackend FAULT_BACKEND = {
    .size = (uint32_t)sizeof(GeasStoreBackend),
    .open = fault_open,
    .close = fault_close,
    .park_put = fault_park_put,
    .park_get = fault_park_get,
    .park_take = fault_park_take,
    .begin = fault_begin,
    .commit = fault_commit,
    .rollback = fault_rollback,
    .reconcile = fault_reconcile,
    .row_find = fault_row_find,
    .row_insert = fault_row_insert,
    .row_update = fault_row_update,
    .row_delete = fault_row_delete,
    .error = fault_error,
    .native = fault_native,
};

#endif /* GEAS_TEST_STORE_FAULT_H */
