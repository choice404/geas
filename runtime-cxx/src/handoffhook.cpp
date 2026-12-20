// Autopark, the park row an instance keeps writing on its own, and the last
// row a release or a break leaves, the C runtime's coursepark.c and the
// last row of handoff.c.
//
// A host arms an instance with a store and a key. From then on every change
// that matters to a resume, a latch, a state, a remedy starting or ending,
// a retry saved, a course landing or finishing a together, marks the
// instance, and the row is written at the next durable point: the outermost
// release of the instance lock on any thread, a course checkpoint after a
// step, a course landing, and the moment before a remedy body runs. A row
// written that way is the row geas_instance_park writes under the same
// rules, so a moment those rules refuse, a pledge body running or a receipt
// nobody waited, leaves the change marked for the next durable point.
//
// A failed write is held on the course: its next operation answers the
// failed status and the course halts on it, so a row read after a crash is
// never older than the last step that finished. A host driven instance
// reports a failed write on stderr and writes again at its next change.
//
// A published release holds every write back: the release writes the last
// row itself, with a course its cancel cut recorded as still running, so
// the instance that claims the row enters that course where it stood. Everything runs under the instance lock, the write opening,
// filling, and closing the store while holding it, and isAutoparkFlushing
// keeps the releases inside that write from writing again
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "core.hpp"
#include "course.hpp"
#include "park.hpp"

namespace geas::rt {

namespace {

// A plain heap copy of a C string, nullptr when out of memory
char* textCopy(const char* s) {
    size_t n = strlen(s) + 1;
    auto* p = static_cast<char*>(malloc(n));
    if (p) memcpy(p, s, n);
    return p;
}

// The write itself, its failure reported here
Status autoparkWrite(GeasContract* c) {
    if (!c->autoparkDsn || !c->isAutoparkDirty || c->isAutoparkFlushing) return Status::Ok;
    if (releasePublished(c) || parkReady(c) != Status::Ok) return Status::Ok;
    c->isAutoparkDirty = 0;
    c->isAutoparkFlushing = 1;
    Status st = parkWrite(c, c->autoparkDsn, c->autoparkKey);
    c->isAutoparkFlushing = 0;
    if (st == Status::Ok) return Status::Ok;
    fprintf(stderr, "[libgeasrt] autopark write for %s failed: %d\n", c->desc->name,
            static_cast<int>(st));
    if (c->course && c->course->held == GEAS_OK) c->course->held = toC(st);
    return st;
}

// The row written with an open episode read as rolled back, the fate the
// reclaim is about to give it, the course as courseLastRow spells it, and a
// break's row read as Broken, the state the reclaim lands, all of it put
// back once written
Status lastRowWrite(GeasContract* c, bool isBreak, uint8_t* saved, size_t nsubs) {
    for (size_t s = 0; s < nsubs; s++) {
        if (c->subTxn[s] == TxnOpen) c->subTxn[s] = TxnRolledBack;
    }
    GeasContractState state = c->state;
    CourseSaved course = courseLastRow(c, isBreak);
    if (isBreak) c->state = GEAS_BROKEN;
    c->isAutoparkFlushing = 1;
    Status st = parkWrite(c, c->autoparkDsn, c->autoparkKey);
    c->isAutoparkFlushing = 0;
    c->state = state;
    courseRestore(c, course);
    if (saved) memcpy(c->subTxn, saved, nsubs);
    return st;
}

}  // namespace

void autoparkMark(GeasContract* c) {
    if (c->autoparkDsn) c->isAutoparkDirty = 1;
}

Status autoparkFlush(GeasContract* c) {
    return autoparkWrite(c);
}

// A release writes only what changed since the last row, a break always
Status lastRow(GeasContract* c, bool isBreak) {
    if (!c->autoparkDsn || (!isBreak && !c->isAutoparkDirty)) return Status::Ok;
    size_t nsubs = c->subTxn ? c->desc->nsubs : 0;
    uint8_t* saved = nullptr;
    if (nsubs > 0) {
        saved = static_cast<uint8_t*>(malloc(nsubs));
        if (!saved) return Status::OOM;
        memcpy(saved, c->subTxn, nsubs);
    }
    Status st = lastRowWrite(c, isBreak, saved, nsubs);
    free(saved);
    if (st != Status::Ok) {
        fprintf(stderr, "[libgeasrt] last row of the %s of %s failed: %d\n",
                isBreak ? "break" : "release", c->desc->name, static_cast<int>(st));
        return st;
    }
    c->isAutoparkDirty = 0;
    return Status::Ok;
}

// Nothing waits on the answer: the break goes on either way
void breakLastRow(GeasContract* c) {
    if (c->isReclaimed || c->flow.isReleased) return;
    (void)lastRow(c, true);
}

// A host thread waits out a delivery that would refuse the first row, so
// the row is written at this call's own release when the instance can be
// parked as it stands
Status setAutopark(GeasContract* c, const char* dsn, const char* key) {
    char* d = nullptr;
    char* k = nullptr;
    if (dsn) {
        d = textCopy(dsn);
        k = textCopy(key);
        if (!d || !k) {
            free(d);
            free(k);
            return Status::OOM;
        }
    }
    InstanceGuard guard(c);
    awaitDelivery(c, Await::Park);
    free(c->autoparkDsn);
    free(c->autoparkKey);
    c->autoparkDsn = d;
    c->autoparkKey = k;
    c->isAutoparkDirty = d ? 1 : 0;
    // A new store, or none, starts with no failure held against it
    if (c->course) c->course->held = GEAS_OK;
    return Status::Ok;
}

}  // namespace geas::rt
