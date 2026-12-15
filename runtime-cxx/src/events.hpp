// The event surface and the thread state behind the instance lock. Every
// hold of an instance lock goes through lockInstance and unlockInstance,
// which count the holds of this thread, so the events an instance queued are
// delivered once the thread lets go of its last instance lock, nested
// contract calls included. A queued instance is reserved to its producer
// until the delivery ends: reads go on from anywhere, a host call that
// mutates waits the delivery out on the instance's deliveryCv, and a hook, a
// body, or a write back meeting another thread's delivery is refused
#pragma once

#include <geas/geas.h>

#include <cstdint>

#include "contract.hpp"
#include "runtime.hpp"

namespace geas::rt {

struct EventNode {
    EventNode* next;
    GeasEventFn fn;
    void* user;
    GeasEvent event;
};

// What a wait for another thread's delivery waits out. All waits for the
// reservation to go, a remedy pass's included, for a break and a free. Live
// stops at another thread's remedy pass, for fulfill and tick. Park waits
// while a park is refused for the delivery
enum class Await : uint8_t { All, Live, Park };

// Whether another thread's delivery holds c, or this thread is inside a
// hook. Reads take no lock
bool eventsBlocked(const GeasContract* c);
bool eventRead(const GeasContract* c);
bool eventParkBlocked(const GeasContract* c);

// The states in which this thread must not block on another thread's work:
// an instance lock held, a delivery or a hook under way
bool threadBusy();
bool holdsInstance();

// Whether this thread runs inside a body, holding an instance lock
bool inBodyHere();

// Whether this thread may wait out another thread's delivery holding one
// instance lock, or holding none before it takes the lock
bool mayAwaitDelivery();
bool hostMayWait();

// Waits on deliveryCv while another thread's delivery holds c in mode, when
// this thread may wait at all, and answers whether it waited. Under the
// instance lock
bool awaitDelivery(GeasContract* c, Await mode);
void deliveryWake(GeasContract* c);

// A ref write back callback is running on this thread
bool inWriteBack();
void enterWriteBack();
void leaveWriteBack();

// Records a cancel once as it enters the locked lifecycle
void eventCancel(GeasContract* c);

// Queues one event under the instance lock, the callback pair captured now
void eventQueue(GeasContract* c, uint32_t kind, const char* item, uint32_t oldState,
                uint32_t newState);

// Emission with no hook is one atomic pointer check
inline void emitEvent(GeasContract* c, uint32_t kind, const char* item, uint32_t oldState) {
    if (__atomic_load_n(&c->rt->eventFn, __ATOMIC_ACQUIRE)) {
        eventQueue(c, kind, item, oldState, static_cast<uint32_t>(c->state));
    }
}

// The counter a testing build fails event allocations through, abi_runtime.cpp
uint32_t* eventAllocFailuresCounter();

}  // namespace geas::rt
