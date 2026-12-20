// The resume in three halves: the read copies the row into an arena, the
// build resolves the registered descriptor the row names and decodes the row
// onto a fresh unpublished instance, and the publish enters it into the
// runtime's table and announces it. A claim runs the same three with its
// take between the build and the publish, so the instance it publishes is
// exactly the row it took.
//
// The row must name the version and the shape hash this runtime registered,
// or an earlier version one of its amends blocks names, which resumes
// through that block, see amend.hpp. Locks: the read and the build hold
// none but the runtime lock for the resolve; the publish takes the instance
// lock above the runtime lock, the order sign keeps
#include <cstdlib>
#include <cstring>

#include "amend.hpp"
#include "core.hpp"
#include "course.hpp"
#include "owned.hpp"
#include "park.hpp"
#include "runtime.hpp"
#include "store.hpp"

namespace geas::rt {

// One allocation of the arena the park queries read their rows into, freed
// wholesale once the row has been decoded or taken
struct ParkChunk {
    ParkChunk* next;
};

namespace {

uint8_t* arenaBytes(void* ctx, uint64_t n) {
    auto** head = static_cast<ParkChunk**>(ctx);
    if (n > SIZE_MAX - sizeof(ParkChunk)) return nullptr;
    auto* chunk = static_cast<ParkChunk*>(malloc(sizeof(ParkChunk) + static_cast<size_t>(n)));
    if (!chunk) return nullptr;
    chunk->next = *head;
    *head = chunk;
    return reinterpret_cast<uint8_t*>(chunk + 1);
}

void arenaFree(ParkChunk* head) {
    while (head) {
        ParkChunk* next = head->next;
        free(head);
        head = next;
    }
}

// Whether the registered descriptor is the one the row was written under
bool isCurrent(const GeasContractDesc& d, const GeasStoreParkRow& row) {
    return static_cast<int64_t>(d.version) == row.version && d.shape_hash == row.shape_hash;
}

// The skew rule sign runs: the row's own version or one an amends block
// names, and a pinned hash that agrees with the registered one. amend is
// the block a row of an earlier version resumes through. Under the runtime
// lock
Result<Resolved> resolveRow(GeasRuntime& rt, const char* name, uint64_t expectedHash,
                            const GeasStoreParkRow& row, const GeasAmendDesc*& amend) {
    const GeasContractDesc* d = findDesc(rt, name);
    if (!d) return Fail(Status::Name);
    bool isAmended = !isCurrent(*d, row);
    amend = isAmended ? amendFind(*d, row.version, row.shape_hash) : nullptr;
    if ((isAmended && !amend) || (expectedHash != 0 && expectedHash != d->shape_hash)) {
        return Fail(Status::Version);
    }
    return resolveTables(rt, d);
}

// The contract name as a NUL terminated copy, then the resolve
Result<Resolved> resolveLocked(GeasRuntime& rt, uint64_t expectedHash, const Resumed& r,
                               const GeasAmendDesc*& amend) {
    const GeasString& name = r.row.contract;
    Owned<char> text(static_cast<char*>(malloc(name.len + 1)));
    if (!text) return Fail(Status::OOM);
    if (name.len) memcpy(text.get(), name.ptr, name.len);
    text[name.len] = 0;
    Guard guard(rt.lock);
    return resolveRow(rt, text.get(), expectedHash, r.row, amend);
}

// The row's state stands once everything it carried checked out, and a
// remedy it caught in flight is owed again or failed
Status buildFrom(GeasContract* c, const GeasPledgeFn* fns, const Resumed& r) {
    const GeasStoreParkRow& row = r.row;
    Status st = copyDispatch(c, fns);
    if (st == Status::Ok) st = r.amend ? resumeAmended(c, *r.amend, row) : resumeRow(c, row);
    if (st == Status::Ok) st = checkInstance(c);
    if (st != Status::Ok) return st;
    c->state = static_cast<GeasContractState>(row.state);
    c->shapeHash = c->desc->shape_hash;
    remedySettle(c);
    return Status::Ok;
}

// An amended instance announces the two versions first, then the resume,
// then whatever the policy of the version it now stands as makes of its
// latches; a break decided there runs its remedies at the first tick, as a
// row resumed Remedying does. The course starts last
void announce(GeasContract* c, const Resumed& r) {
    if (r.amend && __atomic_load_n(&c->rt->eventFn, __ATOMIC_ACQUIRE)) {
        eventQueue(c, GEAS_EVENT_AMENDED, nullptr, static_cast<uint32_t>(r.row.version),
                   c->desc->version);
    }
    emitEvent(c, GEAS_EVENT_RESUMED, nullptr, static_cast<uint32_t>(c->state));
    if (r.amend) evalPolicy(c);
    courseStart(c);
}

}  // namespace

Status resumeRead(GeasRuntime& rt, const char* dsn, const char* key, Resumed& r) {
    memset(static_cast<void*>(&r), 0, sizeof(r));
    GeasStore* s = nullptr;
    Status st = storeOpen(rt, dsn, &s);
    if (st != Status::Ok) return st;
    GeasStoreAlloc alloc = {arenaBytes, &r.arena};
    GeasString kv{reinterpret_cast<uint8_t*>(const_cast<char*>(key)), strlen(key)};
    int isFound = 0;
    st = storeParkGet(*s, kv, alloc, r.row, isFound);
    storeClose(s);
    if (st != Status::Ok) return st;
    if (!isFound) return Status::Name;
    r.row.key = kv;
    if (r.row.state < GEAS_SIGNED || r.row.state > GEAS_REMEDYING) return Status::Type;
    return Status::Ok;
}

Status resumeBuild(GeasRuntime& rt, uint64_t expectedHash, Resumed& r) {
    Result<Resolved> resolved = resolveLocked(rt, expectedHash, r, r.amend);
    if (!resolved) return resolved.error();
    Owned<GeasPledgeFn> fns(resolved->fns);
    Result<GeasContract*> made = instanceNew(rt, *resolved);
    if (!made) return made.error();
    r.c = *made;
    return buildFrom(r.c, fns.get(), r);
}

// The table slot is taken under the runtime lock while the instance lock is
// held, so a runtime tick that finds the instance waits on that lock and
// ticks it only after the resume went out
Status resumePublish(Resumed& r, bool isReserved) {
    GeasContract* c = r.c;
    GeasRuntime& rt = *c->rt;
    // Read before this call takes the instance lock, which would count
    c->isBodyOwned = inBodyHere() ? 1 : 0;
    lockInstance(c);
    rt.lock.lock();
    Status st = instanceAdd(rt, c, isReserved);
    rt.lock.unlock();
    if (st == Status::Ok) {
        // The instance belongs to the table now and the discard leaves it be
        r.c = nullptr;
        announce(c, r);
    }
    unlockInstance(c);
    return st;
}

void resumeDiscard(Resumed& r) {
    if (r.c) instanceFree(r.c);
    r.c = nullptr;
    arenaFree(r.arena);
    r.arena = nullptr;
}

Status instanceResume(GeasRuntime& rt, const char* dsn, const char* key, uint64_t expectedHash,
                      GeasContract** out) {
    *out = nullptr;
    Resumed r;
    Status st = resumeRead(rt, dsn, key, r);
    if (st == Status::Ok) st = resumeBuild(rt, expectedHash, r);
    GeasContract* c = r.c;
    if (st == Status::Ok) st = resumePublish(r, false);
    resumeDiscard(r);
    if (st != Status::Ok) return st;
    *out = c;
    return Status::Ok;
}

}  // namespace geas::rt
