// The store: the backend seam every store call dispatches through, the
// built in SQLite backend behind it, and the park row. The store's own files
// are this header, storeseam.cpp (the seam and the scheme table),
// storesqlite.cpp (the SQLite backend, its keyed rows and park rows), and
// abi_store.cpp (every geas_store_* symbol, out of abi_pending.cpp as each
// lands). A connection belongs to one instance and is touched only under
// that instance's lock; the scheme table rides the runtime under its lock
#pragma once

#include <geas/geas.h>
#include <geas/geas_store.h>

#include "status.hpp"

struct GeasStore {
    GeasStoreBackend backend;
    void* conn;
};

namespace geas::rt {

// TODO: the scheme table, registered before the freeze, a field of
// GeasRuntime below its marked line
struct StoreSchemes;

// Opens dsn through rt's registered schemes, SQLite for every other dsn
Status storeOpen(GeasRuntime& rt, const char* dsn, GeasStore** out);
void storeClose(GeasStore* s);

}  // namespace geas::rt
