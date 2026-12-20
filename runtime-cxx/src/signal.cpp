// Signals: an outside event a host delivers into a live instance. A signal
// is an entry of the pledges table, so the latch, the atom, the item on the
// partial surface, and the after and within terms are the pledge's own
// machinery. No body runs and no future exists: the delivery latches the
// signal fulfilled on the calling thread under the instance lock, keeps the
// payload where a pledge keeps its Ok value, and evaluates the policy. The
// first delivery wins, so a retried webhook changes nothing the second
// time. The order of every check is the C runtime's signal.c
#include "signal.hpp"

#include <cstring>

#include "conform.hpp"
#include "core.hpp"
#include "course.hpp"
#include "desc.hpp"
#include "values.hpp"

namespace geas::rt {

namespace {

// Unit for no arguments, the value for one, a Tuple for several, every
// argument deep copied so nothing the host owns outlives the call
Status buildPayload(GeasContract* c, const GeasValue* args, size_t nargs, GeasValue& out) {
    out = GeasValue{};
    if (nargs == 0) return Status::Ok;
    if (nargs == 1) return deepCopy(c, args[0], out);
    Status st = tupleNew(c, nargs, out);
    if (st != Status::Ok) return st;
    auto* slots = static_cast<GeasValue*>(out.as.list.data);
    for (size_t i = 0; i < nargs; i++) {
        st = deepCopy(c, args[i], slots[i]);
        if (st != Status::Ok) return st;
    }
    return Status::Ok;
}

int32_t findPledge(const GeasContractDesc& d, const char* name) {
    for (uint32_t i = 0; i < d.npledges; i++) {
        if (strcmp(d.pledges[i].name, name) == 0) return static_cast<int32_t>(i);
    }
    return -1;
}

// The state, the name, the kind, the count, the eligibility, the lapse
Result<uint32_t> signalGate(GeasContract* c, const char* name, size_t nargs) {
    if (!isLive(c) || eventsBlocked(c)) return Fail(Status::State);
    int32_t found = findPledge(*c->desc, name);
    if (found < 0) return Fail(Status::Name);
    auto i = static_cast<uint32_t>(found);
    if (!isSignal(*c->desc, i)) return Fail(Status::Type);
    if (nargs != c->desc->pledges[i].nargs) return Fail(Status::Type);
    if (c->flow.pledgeEligibleMs[i] == notEligible) return Fail(Status::State);
    if (c->flow.pledgeLapsed[i]) return Fail(Status::State);
    return i;
}

// A payload that does not conform lands nothing and leaves nothing behind.
// A course polls its waits again on every first delivery
Status deliverFirst(GeasContract* c, uint32_t pidx, const GeasValue* args, size_t nargs) {
    GeasValue payload{};
    HeapBlock* mark = c->heap.mark();
    Status st = buildPayload(c, args, nargs, payload);
    if (st == Status::Ok) st = checkPayload(*c->desc, pidx, payload);
    if (st != Status::Ok) {
        c->heap.release(mark);
        return st;
    }
    const char* name = c->desc->pledges[pidx].name;
    c->pledgeState[pidx] = PledgeFulfilled;
    latched(c, pidx, payload);
    autoparkMark(c);
    emitEvent(c, GEAS_EVENT_LATCH_FULFILLED, name, c->state);
    emitEvent(c, GEAS_EVENT_SIGNAL_DELIVERED, name, c->state);
    evalPolicy(c);
    remedyDrive(c);
    if (c->course) courseWake(c);
    return Status::Ok;
}

}  // namespace

// A host thread waits out another thread's delivery; a hook, a body, or a
// write back keeps the gate's refusal
Status signalDeliver(GeasContract* c, const char* name, const GeasValue* args, size_t nargs) {
    InstanceGuard guard(c);
    awaitDelivery(c, Await::Live);
    tick(c);
    Result<uint32_t> pidx = signalGate(c, name, nargs);
    if (!pidx) return pidx.error();
    if (c->pledgeState[*pidx] != PledgePending) return Status::Ok;
    return deliverFirst(c, *pidx, args, nargs);
}

Status signalPayload(GeasContract* c, const char* name, const GeasValue** out) {
    InstanceGuard guard(c);
    tick(c);
    int32_t found = findPledge(*c->desc, name);
    if (found < 0) return Status::Name;
    auto i = static_cast<uint32_t>(found);
    if (!isSignal(*c->desc, i)) return Status::Type;
    if (!c->flow.pledgeOkSet[i]) return Status::State;
    *out = &c->flow.pledgeOk[i];
    return Status::Ok;
}

}  // namespace geas::rt
