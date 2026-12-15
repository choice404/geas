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

#include <cstdint>

#include "buf.hpp"
#include "iname.hpp"
#include "status.hpp"
#include "sync.hpp"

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
};

namespace geas::rt {

// The registered descriptor under name, nullptr for none. Under the lock
const GeasContractDesc* findDesc(const GeasRuntime& rt, const char* name);

// The host body bound over a pledge or remedy descriptor, nullptr for none.
// Under the lock; the bindings table is the core's, runtime.cpp
GeasPledgeFn findBinding(const GeasRuntime& rt, const void* key);

// The runtime clock in milliseconds. Takes the lock for the read of the
// function pointers and calls them with it released
int64_t runtimeNow(GeasRuntime& rt);

// The registrar behind both register symbols, registrar.cpp
Status registerContract(GeasRuntime& rt, const GeasContractDesc& desc, size_t size);

// dlopen and the module's registrar, registrar.cpp
Status loadModule(GeasRuntime& rt, const char* path);

// Brings a runtime up with nworkers configured and tears it down
Result<GeasRuntime*> runtimeCreate(uint32_t nworkers);
void runtimeFree(GeasRuntime* rt);

}  // namespace geas::rt
