// Event queueing and delivery, and the instance lock door that drives them.
// Producers queue under the instance lock; the outermost release on the
// producing thread claims the queue and delivers it with no runtime lock
// held. The order of every step follows the C runtime's events.c, so the
// sequence a hook sees is the same on both engines
#include "events.hpp"

#include <cstdio>
#include <cstdlib>

#include "core.hpp"
#include "course.hpp"

namespace geas::rt {

namespace {

struct EventThread {
    uint32_t locks;
    uint8_t isDelivering;
    uint8_t isCallback;
    GeasContract* head;
    GeasContract* tail;
};

// Trivial, so the thread locals need no constructor
thread_local EventThread t_events;
thread_local uint32_t t_writeBack;

EventNode* nodeNew() {
#ifdef GEAS_RUNTIME_TESTING
    uint32_t* failures = eventAllocFailuresCounter();
    uint32_t left = __atomic_load_n(failures, __ATOMIC_RELAXED);
    while (left) {
        if (__atomic_compare_exchange_n(failures, &left, left - 1, false, __ATOMIC_RELAXED,
                                        __ATOMIC_RELAXED)) {
            return nullptr;
        }
    }
#endif
    return static_cast<EventNode*>(malloc(sizeof(EventNode)));
}

void* ownerOf(const GeasContract* c) {
    return __atomic_load_n(&c->eventOwner, __ATOMIC_ACQUIRE);
}

void setOwner(GeasContract* c, void* owner) {
    __atomic_store_n(&c->eventOwner, owner, __ATOMIC_RELEASE);
}

// A remedy pass on another thread keeps its reservation to its end
bool otherPass(const GeasContract* c) {
    return c->flow.isRemedyActive && !pthread_equal(c->flow.remedyOwner, pthread_self());
}

bool threadMayWait(uint32_t held) {
    if (t_events.locks != held) return false;
    if (t_events.isDelivering || t_events.isCallback) return false;
    return !inJoinBody() && t_writeBack == 0;
}

bool deliveryHolds(const GeasContract* c, Await mode) {
    if (mode == Await::Park) return eventParkBlocked(c);
    if (!eventsBlocked(c)) return false;
    return mode == Await::All || !otherPass(c);
}

// Links c's queue to this thread when it may claim it, under the instance
// lock. A course run reserves nothing while it keeps the instance: isRelease
// is the outermost release on this thread, where its events are claimed, at
// a retry delay inside the run or when the run ends
void enqueueInstance(GeasContract* c, bool isRelease) {
    if (c->isEventEnqueued || !c->eventHead) return;
    if (!isRelease && courseRunningHere(c)) return;
    if (otherPass(c)) return;
    void* owner = ownerOf(c);
    if (owner && owner != &t_events) return;
    setOwner(c, &t_events);
    c->isEventEnqueued = 1;
    if (t_events.tail) t_events.tail->eventNext = c;
    else t_events.head = c;
    t_events.tail = c;
}

// The LOST marker rides the first queued event's pair, stored in the
// instance so it needs no allocation
bool takeLost(GeasContract* c, const EventNode* node) {
    uint32_t lost = c->eventLost;
    c->eventLost = 0;
    if (!lost) return false;
    c->eventLostValue = node->event;
    c->eventLostValue.kind = GEAS_EVENT_LOST;
    c->eventLostValue.item = nullptr;
    c->eventLostValue.new_state = lost;
    c->eventLostValue.seq = ++c->eventSeq;
    return true;
}

void callHook(GeasEventFn fn, void* user, const GeasEvent* event) {
    t_events.isCallback = 1;
    fn(user, event);
    t_events.isCallback = 0;
}

// Takes c's queue under its lock and runs the callbacks with no lock held
void deliverQueue(GeasContract* c) {
    lockInstance(c);
    c->isEventEnqueued = 0;
    c->isEventDelivering = 1;
    EventNode* node = c->eventHead;
    c->eventHead = nullptr;
    c->eventTail = nullptr;
    c->eventNext = nullptr;
    bool isLost = node && takeLost(c, node);
    unlockInstance(c);
    if (isLost) callHook(node->fn, node->user, &c->eventLostValue);
    while (node) {
        EventNode* next = node->next;
        node->event.seq = ++c->eventSeq;
        callHook(node->fn, node->user, &node->event);
        free(node);
        node = next;
    }
}

// A break published before the reservation is carried out once the
// callbacks returned; a pass on another thread is handed the break instead
void carryCancel(GeasContract* c, bool isOtherPass) {
    if (isOtherPass) {
        if (!c->isReclaimed && (cancelBits(c) & CancelBreak)) c->flow.isBreakPending = 1;
        return;
    }
    if (c->flow.isRemedyActive) return;
    // A release left pending is carried first, a break otherwise. A body
    // still running on another thread keeps the heap, and its fulfillment
    // carries the release when it ends
    if (c->flow.isReleasePending) {
        if (c->flow.inThunk == 0) releaseCarry(c);
        return;
    }
    if (c->isEventCancelled || c->isReclaimed || !(cancelBits(c) & CancelBreak)) return;
    Status status = breakExplicit(c);
    if (status == Status::Ok) return;
    if (__atomic_load_n(&c->breakCallers, __ATOMIC_SEQ_CST)) {
        __atomic_store_n(&c->eventCancelStatus, static_cast<int32_t>(status), __ATOMIC_SEQ_CST);
    } else {
        fprintf(stderr, "[libgeasrt] deferred event cancellation failed: %d\n",
                static_cast<int>(status));
    }
}

void endDelivery(GeasContract* c) {
    lockInstance(c);
    c->isEventDelivering = 0;
    bool isOtherPass = otherPass(c);
    carryCancel(c, isOtherPass);
    if (isOtherPass || (!c->eventHead && !c->flow.isRemedyActive)) setOwner(c, nullptr);
    // A course entry that found this delivery holding the instance runs now
    if (c->course && !ownerOf(c)) courseRedrive(c);
    deliveryWake(c);
    unlockInstance(c);
}

void deliverEvents() {
    if (t_events.isDelivering || !t_events.head) return;
    t_events.isDelivering = 1;
    while (t_events.head) {
        GeasContract* c = t_events.head;
        t_events.head = c->eventNext;
        if (!t_events.head) t_events.tail = nullptr;
        deliverQueue(c);
        endDelivery(c);
    }
    t_events.isDelivering = 0;
}

}  // namespace

bool eventsBlocked(const GeasContract* c) {
    void* owner = ownerOf(c);
    return owner && (owner != &t_events || t_events.isCallback);
}

bool eventRead(const GeasContract* c) {
    return t_events.isCallback || eventsBlocked(c);
}

bool eventParkBlocked(const GeasContract* c) {
    if (!eventsBlocked(c)) return false;
    if (t_events.isCallback) return true;
    return !c->flow.isRemedyActive || c->isEventDelivering || c->isEventEnqueued;
}

bool threadBusy() {
    return t_events.locks > 0 || t_events.isDelivering || t_events.isCallback;
}

bool holdsInstance() {
    return t_events.locks > 0;
}

// The body of a together call holds no lock and still counts
bool inBodyHere() {
    return holdsInstance() || inJoinBody();
}

bool mayAwaitDelivery() {
    return threadMayWait(1);
}

bool hostMayWait() {
    return threadMayWait(0);
}

bool awaitDelivery(GeasContract* c, Await mode) {
    if (!c->flow.isFlowReady || !mayAwaitDelivery()) return false;
    bool isWaited = false;
    while (deliveryHolds(c, mode)) {
        c->flow.deliveryCv.wait(c->mu.native());
        isWaited = true;
    }
    return isWaited;
}

void deliveryWake(GeasContract* c) {
    if (c->flow.isFlowReady) c->flow.deliveryCv.broadcast();
}

bool inWriteBack() {
    return t_writeBack > 0;
}

void enterWriteBack() {
    t_writeBack++;
}

void leaveWriteBack() {
    t_writeBack--;
}

void eventCancel(GeasContract* c) {
    if (c->isEventCancelled) return;
    c->isEventCancelled = 1;
    emitEvent(c, GEAS_EVENT_CANCELLED, nullptr, static_cast<uint32_t>(c->state));
}

void eventQueue(GeasContract* c, uint32_t kind, const char* item, uint32_t oldState,
                uint32_t newState) {
    GeasRuntime& rt = *c->rt;
    if (!__atomic_load_n(&rt.eventFn, __ATOMIC_ACQUIRE)) return;
    rt.lock.lock();
    GeasEventFn fn = __atomic_load_n(&rt.eventFn, __ATOMIC_RELAXED);
    void* user = rt.eventUser;
    rt.lock.unlock();
    if (!fn) return;
    EventNode* node = nodeNew();
    if (!node) {
        if (c->eventLost < UINT32_MAX) c->eventLost++;
        return;
    }
    *node = EventNode{nullptr, fn, user, GeasEvent{}};
    node->event = GeasEvent{sizeof(GeasEvent), kind, c, c->desc->name, item, oldState,
                            newState, runtimeNow(rt), 0};
    if (c->eventTail) c->eventTail->next = node;
    else c->eventHead = node;
    c->eventTail = node;
    enqueueInstance(c, false);
}

void lockInstance(GeasContract* c) {
    c->mu.lock();
    t_events.locks++;
}

bool tryLockInstance(GeasContract* c) {
    if (!c->mu.tryLock()) return false;
    t_events.locks++;
    return true;
}

// The outermost release on this thread is a durable point, where an armed
// autopark writes what changed while the lock was held; then it claims the
// queue and delivers it
void unlockInstance(GeasContract* c) {
    if (t_events.locks == 1 && c->isAutoparkDirty) autoparkFlush(c);
    enqueueInstance(c, t_events.locks == 1);
    bool isIdle = !c->eventHead && !c->isEventDelivering && !c->flow.isRemedyActive;
    if (isIdle && __atomic_load_n(&c->eventOwner, __ATOMIC_RELAXED) == &t_events) {
        setOwner(c, nullptr);
        if (c->course) courseRedrive(c);
        deliveryWake(c);
    }
    t_events.locks--;
    c->mu.unlock();
    if (t_events.locks == 0) deliverEvents();
}

}  // namespace geas::rt
