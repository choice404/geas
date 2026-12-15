// The store backend seam. Every call on a connection dispatches through the
// GeasStoreBackend table the connection was opened with, the built in SQLite
// one or one a host registered under a scheme, so nothing above this file
// knows which backend holds its rows. A registration copies the table in
// under the runtime lock while the runtime is not frozen, and an open reads
// the scheme table under a leaf lock held only to copy one entry
#include <pthread.h>

#include <cstdlib>
#include <cstring>

#include "owned.hpp"
#include "runtime.hpp"
#include "store.hpp"

namespace geas::rt {

namespace {

constexpr size_t sqlitePrefixLen = 7;

bool schemeCharOk(char ch, bool isFirst) {
    if (ch >= 'a' && ch <= 'z') return true;
    if (isFirst) return false;
    return (ch >= '0' && ch <= '9') || ch == '+' || ch == '-' || ch == '.';
}

// The length of the scheme that leads text up to stop, 0 when the text is
// not a scheme name
size_t schemeSpan(const char* text, char stop) {
    size_t n = 0;
    while (text[n] && text[n] != stop) {
        if (n >= GEAS_STORE_SCHEME_MAX || !schemeCharOk(text[n], n == 0)) return 0;
        n++;
    }
    return text[n] == stop ? n : 0;
}

// The names the built in backend keeps
bool schemeReserved(const char* name, size_t len) {
    return (len == 6 && memcmp(name, "sqlite", 6) == 0) ||
           (len == 4 && memcmp(name, "file", 4) == 0);
}

// What SQLite opens for dsn: the text past a "sqlite:" prefix, or all of it
const char* sqliteTarget(const char* dsn) {
    if (strncmp(dsn, "sqlite:", sqlitePrefixLen) == 0) return dsn + sqlitePrefixLen;
    return dsn;
}

// The table as the runtime keeps it, zero past the bytes the backend filled
GeasStoreBackend backendCopy(const GeasStoreBackend& backend) {
    GeasStoreBackend copy;
    memset(static_cast<void*>(&copy), 0, sizeof(copy));
    size_t n = backend.size < sizeof(copy) ? backend.size : sizeof(copy);
    memcpy(static_cast<void*>(&copy), &backend, n);
    copy.size = static_cast<uint32_t>(n);
    return copy;
}

bool backendComplete(const GeasStoreBackend& b) {
    return b.open && b.close && b.park_put && b.park_get && b.park_take;
}

Status openWith(const GeasStoreBackend& backend, void* user, const char* target,
                GeasStore** out) {
    auto* s = allocZeroed<GeasStore>();
    if (!s) return Status::OOM;
    s->backend = backend;
    GeasStatus st = backend.open(user, target, &s->conn);
    if (st != GEAS_OK) {
        free(s);
        return fromC(st);
    }
    *out = s;
    return Status::Ok;
}

// Copies the entry registered under the scheme that leads dsn
bool schemeFind(StoreSchemes& schemes, const char* dsn, size_t len, StoreScheme& found) {
    Guard guard(schemes.mu);
    for (const StoreScheme& e : schemes.entries) {
        if (strlen(e.name) != len || memcmp(e.name, dsn, len) != 0) continue;
        found = e;
        return true;
    }
    return false;
}

// Adds the entry under the leaf lock, a name already there refused
Status schemeAdd(StoreSchemes& schemes, const StoreScheme& entry) {
    Guard guard(schemes.mu);
    for (const StoreScheme& e : schemes.entries) {
        if (strcmp(e.name, entry.name) == 0) return Status::Name;
    }
    return schemes.entries.push(entry);
}

// ---- the scheme tables until the runtime carries its own ----

// TODO: drop with the weak runtimeSchemes once GeasRuntime holds the field.
// One table per runtime address, never freed, so a runtime shut down and a
// new one at the same address share a table
struct SchemesSlot {
    GeasRuntime* rt;
    StoreSchemes* schemes;
};

pthread_mutex_t g_slotsMu = PTHREAD_MUTEX_INITIALIZER;
Buf<SchemesSlot> g_slots;

StoreSchemes* slotFor(GeasRuntime* rt) {
    for (const SchemesSlot& slot : g_slots) {
        if (slot.rt == rt) return slot.schemes;
    }
    auto* schemes = allocZeroed<StoreSchemes>();
    if (!schemes) return nullptr;
    if (storeSchemesInit(*schemes) != Status::Ok || g_slots.push({rt, schemes}) != Status::Ok) {
        free(schemes);
        return nullptr;
    }
    return schemes;
}

}  // namespace

__attribute__((weak)) StoreSchemes* runtimeSchemes(GeasRuntime& rt) {
    pthread_mutex_lock(&g_slotsMu);
    StoreSchemes* schemes = slotFor(&rt);
    pthread_mutex_unlock(&g_slotsMu);
    return schemes;
}

// ---- the scheme table ----

Status storeSchemesInit(StoreSchemes& schemes) {
    return schemes.mu.init(LockRank::Leaf);
}

void storeSchemesFree(StoreSchemes& schemes) {
    schemes.entries.freeAll();
    schemes.mu.destroy();
}

Status storeRegister(GeasRuntime& rt, const char* scheme, const GeasStoreBackend& backend,
                     void* user) {
    if (backend.size < GEAS_STORE_BACKEND_V1_SIZE) return Status::Version;
    StoreScheme entry;
    memset(static_cast<void*>(&entry), 0, sizeof(entry));
    entry.backend = backendCopy(backend);
    entry.user = user;
    if (!backendComplete(entry.backend)) return Status::Type;
    size_t len = schemeSpan(scheme, '\0');
    if (len == 0 || schemeReserved(scheme, len)) return Status::Name;
    memcpy(entry.name, scheme, len);
    StoreSchemes* schemes = runtimeSchemes(rt);
    if (!schemes) return Status::OOM;
    // The runtime lock orders the registration against the freeze
    Guard guard(rt.lock);
    if (rt.isFrozen) return Status::State;
    return schemeAdd(*schemes, entry);
}

// ---- opening and closing ----

Status storeOpenSQLite(const char* dsn, GeasStore** out) {
    *out = nullptr;
    if (!dsn) return Status::Store;
    return openWith(sqliteBackend(), nullptr, sqliteTarget(dsn), out);
}

Status storeOpen(GeasRuntime& rt, const char* dsn, GeasStore** out) {
    *out = nullptr;
    if (!dsn) return Status::Store;
    size_t len = schemeSpan(dsn, ':');
    StoreScheme entry;
    StoreSchemes* schemes = len ? runtimeSchemes(rt) : nullptr;
    if (schemes && schemeFind(*schemes, dsn, len, entry)) {
        return openWith(entry.backend, entry.user, dsn + len + 1, out);
    }
    return storeOpenSQLite(dsn, out);
}

void storeClose(GeasStore* s) {
    if (!s) return;
    s->backend.close(s->conn);
    free(s);
}

// ---- the store side of sign ----

namespace {

// The dsn vow of d as a NUL terminated copy on plain heap, UNBOUND when the
// vow is absent or not a String
Status dsnOf(const GeasContractDesc& d, const GeasValue* vowVals, Owned<char>& dsn) {
    const GeasValue* v = nullptr;
    for (uint32_t i = 0; i < d.nvows && !v; i++) {
        if (strcmp(d.vows[i].name, "dsn") == 0) v = vowVals ? &vowVals[i] : nullptr;
    }
    if (!v || v->ty != GEAS_TY_STRING) return Status::Unbound;
    dsn.reset(static_cast<char*>(malloc(static_cast<size_t>(v->as.s.len) + 1)));
    if (!dsn) return Status::OOM;
    if (v->as.s.len) memcpy(dsn.get(), v->as.s.ptr, static_cast<size_t>(v->as.s.len));
    dsn[v->as.s.len] = 0;
    return Status::Ok;
}

}  // namespace

Status storeSignOpen(GeasRuntime& rt, const GeasContractDesc& d, const GeasValue* vowVals,
                     GeasStore** out) {
    *out = nullptr;
    if (d.nschemas == 0) return Status::Ok;
    Owned<char> dsn;
    Status st = dsnOf(d, vowVals, dsn);
    if (st != Status::Ok) return st;
    GeasStore* s = nullptr;
    st = storeOpen(rt, dsn.get(), &s);
    if (st != Status::Ok) return st;
    for (uint32_t i = 0; i < d.nschemas; i++) {
        st = storeReconcile(*s, &d.schemas[i]);
        if (st == Status::Ok) continue;
        storeClose(s);
        return st;
    }
    *out = s;
    return Status::Ok;
}

}  // namespace geas::rt
