// Host bodies over pledges and remedies. The bindings live on the runtime,
// one per descriptor entry, keyed by the entry's address, since the
// descriptor tables are the module's read only data. A sign copies them
// into the instance, so a body always runs the binding its instance signed
// with, and a user binding is called through that copy with its user pointer
#include <cstdlib>
#include <cstring>

#include "core.hpp"
#include "desc.hpp"
#include "owned.hpp"
#include "runtime.hpp"

namespace geas::rt {

namespace {

struct BindTarget {
    const void* key;
    bool isSignal;
};

// Pledges first, then remedies; a remedies table not yet validated by any
// sign is stepped over where it is missing or unnamed
bool targetIn(const GeasContractDesc& d, const char* member, BindTarget& out) {
    for (uint32_t i = 0; i < d.npledges; i++) {
        if (strcmp(d.pledges[i].name, member) != 0) continue;
        out = BindTarget{&d.pledges[i], isSignal(d, i)};
        return true;
    }
    for (uint32_t r = 0; d.remedies && r < d.nremedies; r++) {
        if (!d.remedies[r].name || strcmp(d.remedies[r].name, member) != 0) continue;
        out = BindTarget{&d.remedies[r], false};
        return true;
    }
    return false;
}

bool targetMangled(const GeasContractDesc& d, const char* name, BindTarget& out) {
    for (uint32_t i = 0; i < d.npledges; i++) {
        if (!d.pledges[i].mangled || strcmp(d.pledges[i].mangled, name) != 0) continue;
        out = BindTarget{&d.pledges[i], isSignal(d, i)};
        return true;
    }
    for (uint32_t r = 0; d.remedies && r < d.nremedies; r++) {
        if (!d.remedies[r].mangled || strcmp(d.remedies[r].mangled, name) != 0) continue;
        out = BindTarget{&d.remedies[r], false};
        return true;
    }
    return false;
}

// "Contract.member" or a mangled symbol. Under the lock
bool resolveName(const GeasRuntime& rt, const char* name, BindTarget& out) {
    const char* dot = strchr(name, '.');
    if (dot && dot != name && dot[1] != '\0') {
        size_t clen = static_cast<size_t>(dot - name);
        for (const GeasContractDesc* d : rt.descs) {
            if (strncmp(d->name, name, clen) != 0 || d->name[clen] != '\0') continue;
            return targetIn(*d, dot + 1, out);
        }
        return false;
    }
    for (const GeasContractDesc* d : rt.descs) {
        if (targetMangled(*d, name, out)) return true;
    }
    return false;
}

Status putBinding(GeasRuntime& rt, const Binding& b) {
    for (Binding& held : rt.bindings) {
        if (held.key != b.key) continue;
        held = b;
        return Status::Ok;
    }
    return rt.bindings.push(b);
}

}  // namespace

// Marks a dispatch slot whose body is a user binding; callPledge never
// reaches it, since the instance's snapshot holds the binding
GeasStatus boundUserBody(void*, const GeasValue*, size_t, GeasValue*) {
    return GEAS_ERR_STATE;
}

GeasPledgeFn findBinding(const GeasRuntime& rt, const void* key) {
    for (const Binding& b : rt.bindings) {
        if (b.key != key) continue;
        return b.userFn ? boundUserBody : b.fn;
    }
    return nullptr;
}

Status bindBody(GeasRuntime& rt, const char* name, GeasPledgeFn fn, GeasPledgeUserFn userFn,
                void* user) {
    Guard guard(rt.lock);
    if (rt.isFrozen) return Status::State;
    BindTarget target{};
    if (!resolveName(rt, name, target)) return Status::Name;
    // A signal is delivered, never run, so there is nothing to bind
    if (target.isSignal) return Status::Type;
    return putBinding(rt, Binding{target.key, fn, userFn, user});
}

Result<Binding*> snapshotBindings(const GeasRuntime& rt) {
    size_t n = rt.bindings.size();
    if (n == 0) return nullptr;
    Binding* copy = allocZeroedArray<Binding>(n + 1);
    if (!copy) return Fail(Status::OOM);
    memcpy(copy, rt.bindings.data(), n * sizeof(Binding));
    return copy;
}

const Binding* instanceBinding(const GeasContract* c, const void* key) {
    for (const Binding* b = c->bindings; b && b->key; b++) {
        if (b->key == key) return b;
    }
    return nullptr;
}

Status callPledge(GeasContract* c, uint32_t pidx, GeasPledgeFn fn, GeasValue* frame,
                  size_t nargs, GeasValue* out) {
    const Binding* b = instanceBinding(c, &c->desc->pledges[pidx]);
    if (b && b->userFn) return fromC(b->userFn(b->user, c, frame, nargs, out));
    return fromC(fn(c, frame, nargs, out));
}

}  // namespace geas::rt
