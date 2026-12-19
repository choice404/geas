#include "sync.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>

namespace geas::rt {

#ifdef GEAS_DEBUG_LOCKS

// The ranks this thread holds, innermost last. Trivial, so the thread local
// needs no constructor
inline constexpr uint32_t maxHeldRanks = 64;
thread_local uint8_t t_heldRanks[maxHeldRanks];
thread_local uint32_t t_heldCount;

void rankAcquire(LockRank rank) {
    auto want = static_cast<uint8_t>(rank);
    for (uint32_t i = 0; i < t_heldCount; i++) {
        if (t_heldRanks[i] <= want) continue;
        fprintf(stderr, "[libgeasrt] lock order: rank %u taken under rank %u\n",
                static_cast<unsigned>(want), static_cast<unsigned>(t_heldRanks[i]));
        abort();
    }
    if (t_heldCount < maxHeldRanks) t_heldRanks[t_heldCount] = want;
    t_heldCount++;
}

void rankRelease(LockRank rank) {
    auto want = static_cast<uint8_t>(rank);
    uint32_t live = t_heldCount < maxHeldRanks ? t_heldCount : maxHeldRanks;
    t_heldCount--;
    // Locks may let go out of order, so the latest hold of the rank goes
    for (uint32_t i = live; i-- > 0;) {
        if (t_heldRanks[i] != want) continue;
        for (uint32_t j = i; j + 1 < live; j++) t_heldRanks[j] = t_heldRanks[j + 1];
        return;
    }
}

#else

void rankAcquire(LockRank) {}
void rankRelease(LockRank) {}

#endif

Status Mutex::init(LockRank rank) {
    rank_ = rank;
    return pthread_mutex_init(&mu_, nullptr) == 0 ? Status::Ok : Status::OOM;
}

void Mutex::destroy() {
    pthread_mutex_destroy(&mu_);
}

void Mutex::lock() {
    rankAcquire(rank_);
    pthread_mutex_lock(&mu_);
}

bool Mutex::tryLock() {
    if (pthread_mutex_trylock(&mu_) != 0) return false;
    rankAcquire(rank_);
    return true;
}

// The rank is read before the release, since the last holder of a lock may
// free the memory it lives in the moment it is let go
void Mutex::unlock() {
    LockRank rank = rank_;
    pthread_mutex_unlock(&mu_);
    rankRelease(rank);
}

Status RecursiveMutex::init(LockRank rank) {
    rank_ = rank;
    pthread_mutexattr_t attr;
    if (pthread_mutexattr_init(&attr) != 0) return Status::OOM;
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    int rc = pthread_mutex_init(&mu_, &attr);
    pthread_mutexattr_destroy(&attr);
    return rc == 0 ? Status::Ok : Status::OOM;
}

void RecursiveMutex::destroy() {
    pthread_mutex_destroy(&mu_);
}

void RecursiveMutex::lock() {
    rankAcquire(rank_);
    pthread_mutex_lock(&mu_);
}

bool RecursiveMutex::tryLock() {
    if (pthread_mutex_trylock(&mu_) != 0) return false;
    rankAcquire(rank_);
    return true;
}

void RecursiveMutex::unlock() {
    LockRank rank = rank_;
    pthread_mutex_unlock(&mu_);
    rankRelease(rank);
}

Status CondVar::init() {
    pthread_condattr_t attr;
    if (pthread_condattr_init(&attr) != 0) return Status::OOM;
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    int rc = pthread_cond_init(&cv_, &attr);
    pthread_condattr_destroy(&attr);
    return rc == 0 ? Status::Ok : Status::OOM;
}

void CondVar::destroy() {
    pthread_cond_destroy(&cv_);
}

void CondVar::wait(pthread_mutex_t* mu) {
    pthread_cond_wait(&cv_, mu);
}

bool CondVar::waitFor(pthread_mutex_t* mu, int64_t ms) {
    timespec until = monotonicAfter(ms);
    int rc = pthread_cond_timedwait(&cv_, mu, &until);
    if (rc != 0 && rc != ETIMEDOUT) {
        fprintf(stderr, "[libgeasrt] timed wait failed: %d\n", rc);
    }
    return rc == ETIMEDOUT;
}

int CondVar::waitUntil(pthread_mutex_t* mu, const timespec& until) {
    return pthread_cond_timedwait(&cv_, mu, &until);
}

void CondVar::signal() {
    pthread_cond_signal(&cv_);
}

void CondVar::broadcast() {
    pthread_cond_broadcast(&cv_);
}

timespec monotonicAfter(int64_t ms) {
    timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (ms < 0) ms = 0;
    int64_t secs = ms / 1000;
    long nanos = now.tv_nsec + static_cast<long>(ms % 1000) * 1000000L;
    if (nanos >= 1000000000L) {
        nanos -= 1000000000L;
        secs++;
    }
    timespec at;
    at.tv_sec = now.tv_sec > INT64_MAX - secs ? INT64_MAX : now.tv_sec + secs;
    at.tv_nsec = nanos;
    return at;
}

}  // namespace geas::rt
