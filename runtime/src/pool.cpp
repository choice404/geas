// The worker pool: nworkers threads draining one queue intrusive through
// the futures, so queueing allocates nothing. Workers finish what is queued
// before they leave at shutdown, so a wait is never stranded. Every node on
// the queue holds its instance's memory from the enqueue until its worker
// is done with it, so a host may free an ended instance whose nodes are
// still queued. The queue lock is a leaf; nothing else is taken while it is
// held
#include <cstdlib>

#include "contract.hpp"
#include "course.hpp"
#include "future.hpp"
#include "owned.hpp"
#include "runtime.hpp"

namespace geas::rt {

namespace {

// Raised on pool workers: a synchronous fulfillment from a body runs
// inline on the worker instead of riding the queue it drains
thread_local uint8_t t_poolWorker;

GeasFuture* dequeue(GeasRuntime& rt) {
    Guard guard(rt.qmu);
    while (!rt.qhead && !rt.isQueueStopped) rt.qcv.wait(rt.qmu.native());
    GeasFuture* f = rt.qhead;
    if (!f) return nullptr;
    rt.qhead = f->qnext;
    if (!rt.qhead) rt.qtail = nullptr;
    return f;
}

// A course's node is the course's own memory and goes to the course engine
// with no receipt hold to drop; a receipt's hold ends with its task. The
// instance is read first, since neither node may be touched once its task
// returned, and its hold goes last
void runNode(GeasFuture* f) {
    GeasContract* c = f->c;
    if (f->courseNode) {
        courseTask(f);
    } else {
        runTask(f);
        futureUnref(f);
    }
    poolDrop(c);
}

void* workerMain(void* arg) {
    auto& rt = *static_cast<GeasRuntime*>(arg);
    t_poolWorker = 1;
    for (GeasFuture* f = dequeue(rt); f; f = dequeue(rt)) runNode(f);
    return nullptr;
}

void stopQueue(GeasRuntime& rt) {
    Guard guard(rt.qmu);
    rt.isQueueStopped = 1;
    rt.qcv.broadcast();
}

void joinWorkers(GeasRuntime& rt, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) pthread_join(rt.workers[i], nullptr);
}

Status queueInit(GeasRuntime& rt) {
    if (rt.qmu.init(LockRank::Leaf) != Status::Ok) return Status::OOM;
    if (rt.qcv.init() == Status::Ok) return Status::Ok;
    rt.qmu.destroy();
    return Status::OOM;
}

}  // namespace

bool onPoolWorker() {
    return t_poolWorker != 0;
}

// A worker that cannot be started stops the ones before it
Status poolStart(GeasRuntime& rt) {
    if (queueInit(rt) != Status::Ok) return Status::OOM;
    rt.workers = allocZeroedArray<pthread_t>(rt.nworkers);
    Status st = rt.workers ? Status::Ok : Status::OOM;
    for (uint32_t i = 0; st == Status::Ok && i < rt.nworkers; i++) {
        if (pthread_create(&rt.workers[i], nullptr, workerMain, &rt) == 0) continue;
        stopQueue(rt);
        joinWorkers(rt, i);
        st = Status::OOM;
    }
    if (st == Status::Ok) return st;
    free(rt.workers);
    rt.workers = nullptr;
    rt.qcv.destroy();
    rt.qmu.destroy();
    return st;
}

void poolStop(GeasRuntime& rt) {
    stopQueue(rt);
    joinWorkers(rt, rt.nworkers);
    free(rt.workers);
    rt.workers = nullptr;
}

void poolEnqueue(GeasRuntime& rt, GeasFuture* f) {
    poolHold(f->c);
    Guard guard(rt.qmu);
    f->qnext = nullptr;
    if (rt.qtail) rt.qtail->qnext = f;
    else rt.qhead = f;
    rt.qtail = f;
    rt.qcv.signal();
}

}  // namespace geas::rt
