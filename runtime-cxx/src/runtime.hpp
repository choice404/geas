// GeasRuntime, the engine's root. The registry half lives here and is
// whole: the descriptor copies, the loaded modules, the iname table, the
// freeze, and the clock. The pool, the ticker, the bindings, the event hook,
// and the store schemes are the core's and the store's to add, each as
// fields of their own below the marked line, with the lock order instance,
// then runtime, then future.
//
// Every field is zero until geas_runtime_init, so the struct comes from
// calloc, and runtimeFree is its whole teardown
#pragma once

#include <geas/geas.h>

#include <pthread.h>

#include <cstdint>

#include "buf.hpp"
#include "iname.hpp"
#include "status.hpp"
#include "store.hpp"
#include "sync.hpp"

namespace geas::rt {

// A host body bound over one pledge or remedy descriptor. key is the address
// of the GeasPledgeDesc or GeasRemedyDesc it covers; exactly one of fn and
// userFn is set, and user is borrowed for userFn alone
struct Binding {
    const void* key;
    GeasPledgeFn fn;
    GeasPledgeUserFn userFn;
    void* user;
};

}  // namespace geas::rt

struct GeasRuntime {
    // Guards every table below, rank Runtime
    geas::rt::Mutex lock;

    // The runtime's own full size copies of the registered descriptors, zero
    // past whatever size the registrar reported; the tables they point at
    // stay the module's
    geas::rt::Buf<GeasContractDesc*> descs;
    geas::rt::Buf<void*> modules;
    geas::rt::InameTable inames;
    uint8_t isFrozen;

    // Every instance not yet freed; an instance knows its slot
    geas::rt::Buf<GeasContract*> instances;

    // The clock and the sleep, nullptr selecting the defaults, read under the
    // lock and called with it released
    GeasClockFn nowFn;
    GeasSleepFn sleepFn;
    void* clockUser;

    // The pool width geas_runtime_init settled on
    uint32_t nworkers;

    // ---- the core's fields from here on ----

    // The host bindings, one per descriptor at most, under the lock
    geas::rt::Buf<geas::rt::Binding> bindings;

    // The event hook, fn read atomically and paired with user under the lock
    GeasEventFn eventFn;
    void* eventUser;

    // The pool: nworkers threads draining one intrusive queue of futures.
    // qmu is a leaf, never held while another lock is taken
    pthread_t* workers;
    GeasFuture* qhead;
    GeasFuture* qtail;
    uint8_t isQueueStopped;
    geas::rt::Mutex qmu;
    geas::rt::CondVar qcv;

    // Raised once at shutdown before any join, read atomically
    uint32_t isShuttingDown;

    // The ticker thread. The flags live under the lock; the thread waits its
    // interval on tickerCv under tickerMu, a leaf pair built at start and
    // destroyed after the join
    pthread_t ticker;
    uint8_t isTickerRunning;
    uint8_t isTickerStopping;
    uint8_t isTickerStop;
    uint32_t tickerMs;
    geas::rt::Mutex tickerMu;
    geas::rt::CondVar tickerCv;

    // The registered store schemes under a leaf lock of their own
    geas::rt::StoreSchemes schemes;

    // ---- the handoff's fields from here on ----

    // Table slots held for claimed instances built but not yet published,
    // counted against the table's room, under the lock
    size_t nreserved;
};

namespace geas::rt {

// The registered descriptor under name, nullptr for none. Under the lock
const GeasContractDesc* findDesc(const GeasRuntime& rt, const char* name);

// The host body bound over a pledge or remedy descriptor, nullptr for none.
// A user binding answers boundUserBody, which only marks the dispatch slot:
// the call itself goes through the instance's binding snapshot. Under the
// lock, bind.cpp
GeasPledgeFn findBinding(const GeasRuntime& rt, const void* key);
GeasStatus boundUserBody(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out);

// geas_pledge_bind and geas_pledge_bind_user, bind.cpp
Status bindBody(GeasRuntime& rt, const char* name, GeasPledgeFn fn, GeasPledgeUserFn userFn,
                void* user);

// A copy of the bindings for one instance, ended by a null key, nullptr when
// there are none. Under the lock, bind.cpp
Result<Binding*> snapshotBindings(const GeasRuntime& rt);

// The runtime clock in milliseconds. Takes the lock for the read of the
// function pointers and calls them with it released
int64_t runtimeNow(GeasRuntime& rt);

// The registrar behind both register symbols, registrar.cpp
Status registerContract(GeasRuntime& rt, const GeasContractDesc& desc, size_t size);

// dlopen and the module's registrar, registrar.cpp
Status loadModule(GeasRuntime& rt, const char* path);

// Brings a runtime up with nworkers pool threads and tears it down
Result<GeasRuntime*> runtimeCreate(uint32_t nworkers);
void runtimeFree(GeasRuntime* rt);

// The ordered shutdown: refused from a body, a hook, or a write back, then
// the flag, the retry waits woken, the pool joined, and the teardown
void runtimeShutdown(GeasRuntime* rt);

// The event hook registration, under the lock
void setEventHook(GeasRuntime& rt, GeasEventFn fn, void* user);

// The instance table with its reservations, under the lock: a slot held for
// an instance not yet published, its release, and the add a sign or a
// resume publishes through, which spends a held slot when isReserved
Status instanceReserve(GeasRuntime& rt);
void instanceUnreserve(GeasRuntime& rt);
Status instanceAdd(GeasRuntime& rt, GeasContract* c, bool isReserved);

// ---- the pool, pool.cpp ----

Status poolStart(GeasRuntime& rt);
void poolStop(GeasRuntime& rt);
void poolEnqueue(GeasRuntime& rt, GeasFuture* f);

// Whether this thread is one of the pool's workers
bool onPoolWorker();

}  // namespace geas::rt
