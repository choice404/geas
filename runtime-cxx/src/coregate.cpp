// The lazy tick and the gate a fulfillment passes before its body runs,
// each in the order of checks of the C runtime's terms.c
#include "core.hpp"
#include "course.hpp"
#include "desc.hpp"
#include "runtime.hpp"

namespace geas::rt {

// A no op inside a body on this instance and during a delivery, so a
// contract never breaks underneath a body it runs
void tick(GeasContract* c) {
    if (c->flow.inThunk > 0 || eventRead(c)) return;
    if (isLive(c)) termsTick(c);
    remedyDrive(c);
    if (c->course) courseTick(c);
}

// Another thread's delivery is waited out first, the course's way on the
// course's own paths, so everything after reads the instance as it stands
// then. A break or a release ends the instance and refuses new work at
// once; a plain request leaves it live
Status fulfillGate(GeasContract* c, uint32_t pidx) {
    settleDelivery(c);
    if ((cancelBits(c) & (CancelBreak | CancelRelease)) || eventsBlocked(c)) {
        return Status::State;
    }
    if (isShuttingDown(*c->rt)) return Status::State;
    tick(c);
    if (!isLive(c)) return Status::State;
    if (pidx >= c->desc->npledges) return Status::Name;
    if (isSignal(*c->desc, pidx)) return Status::Type;
    return termsGate(c, pidx);
}

}  // namespace geas::rt
