// Thin wrappers over pthread: Mutex, RecursiveMutex, CondVar on the monotonic
// clock, and a scoped Guard. Each is all zero until init and torn down by an
// explicit destroy, so it rides inside a calloc'd struct. CondVar waits through
// pthread_cond_timedwait, which the gates wrap at link time.
//
// The lock order is instance, then runtime, then future, with leaf locks
// below all three. A build with GEAS_DEBUG_LOCKS checks it on every
// acquisition: each lock carries a rank, the thread keeps the ranks it holds,
// and taking a rank below one already held aborts with a line on stderr. Two
// instance locks may nest, the cross contract call's tree of instances
#pragma once

#include <pthread.h>

#include <cstdint>
#include <ctime>

#include "status.hpp"

namespace geas::rt {

enum class LockRank : uint8_t {
    Instance = 1,
    Runtime = 2,
    Future = 3,
    Leaf = 4,
};

// The rank bookkeeping, no ops unless GEAS_DEBUG_LOCKS is defined
void rankAcquire(LockRank rank);
void rankRelease(LockRank rank);

class Mutex {
public:
    Status init(LockRank rank);
    void destroy();
    void lock();
    bool tryLock();
    void unlock();
    pthread_mutex_t* native() { return &mu_; }

private:
    pthread_mutex_t mu_;
    LockRank rank_;
};

class RecursiveMutex {
public:
    Status init(LockRank rank);
    void destroy();
    void lock();
    bool tryLock();
    void unlock();
    pthread_mutex_t* native() { return &mu_; }

private:
    pthread_mutex_t mu_;
    LockRank rank_;
};

class CondVar {
public:
    // A condition variable on CLOCK_MONOTONIC, so a wall clock stepped back
    // never stretches a timed wait
    Status init();
    void destroy();
    void wait(pthread_mutex_t* mu);
    // Waits until notified or ms of monotonic time pass; true on a timeout
    bool waitFor(pthread_mutex_t* mu, int64_t ms);
    // Waits until notified or the monotonic time until passes, and answers
    // what pthread_cond_timedwait answered
    int waitUntil(pthread_mutex_t* mu, const timespec& until);
    void signal();
    void broadcast();

private:
    pthread_cond_t cv_;
};

template <class M>
class Guard {
public:
    explicit Guard(M& mu) : mu_(mu) { mu_.lock(); }
    ~Guard() { mu_.unlock(); }
    Guard(const Guard&) = delete;
    Guard& operator=(const Guard&) = delete;

private:
    M& mu_;
};

// The absolute monotonic time ms from now, held at the far end of time
// instead of wrapping
timespec monotonicAfter(int64_t ms);

}  // namespace geas::rt
