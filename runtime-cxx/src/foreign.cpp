// The foreign symbols. An abstract pledge or remedy declared with
// [abi: "c", symbol: "NAME"] binds to the function the process exports under
// NAME, found with dlsym(RTLD_DEFAULT, NAME) after a host binding and a
// compiled body. The symbol stays out of every hash, the way every other
// attribute does
#include <dlfcn.h>

#include <cstring>

#include "desc.hpp"

namespace geas::rt {

namespace {

// The function a name resolves to in the global scope, nullptr for none. The
// object pointer dlsym answers is copied into the function pointer, the
// conversion POSIX guarantees for dlsym
GeasPledgeFn lookupSymbol(const char* name) {
    if (!name) return nullptr;
    void* found = dlsym(RTLD_DEFAULT, name);
    if (!found) return nullptr;
    GeasPledgeFn fn = nullptr;
    memcpy(&fn, &found, sizeof(fn));
    return fn;
}

}  // namespace

GeasPledgeFn foreignPledge(const GeasContractDesc& d, uint32_t i) {
    if (!d.pledge_symbols || i >= d.npledges) return nullptr;
    return lookupSymbol(d.pledge_symbols[i]);
}

GeasPledgeFn foreignRemedy(const GeasContractDesc& d, uint32_t r) {
    if (!d.remedy_symbols || r >= d.nremedies) return nullptr;
    return lookupSymbol(d.remedy_symbols[r]);
}

// A symbol rides only an abstract pledge or an abstract remedy, never a
// signal or an entry with a compiled body
Status validateSymbols(const GeasContractDesc& d) {
    for (uint32_t i = 0; d.pledge_symbols && i < d.npledges; i++) {
        if (!d.pledge_symbols[i]) continue;
        if (isSignal(d, i) || d.pledges[i].fn) return Status::Type;
    }
    for (uint32_t r = 0; d.remedy_symbols && r < d.nremedies; r++) {
        if (d.remedy_symbols[r] && d.remedies[r].fn) return Status::Type;
    }
    return Status::Ok;
}

}  // namespace geas::rt
