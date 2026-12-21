/* courseticker.c: the clock the course engine waits on and the ticker
 * thread. A course's host wait and the ticker's interval are timed waits on
 * condition variables built on CLOCK_MONOTONIC, so neither follows a wall
 * clock stepped back. The ticker is one thread per runtime that runs
 * geas_runtime_tick every interval, so a sleep, a within, a lane's wait, or
 * a term falls due without a host thread ticking.
 *
 * Locks. The ticker's flags live under the runtime lock; the thread waits
 * its interval on ticker_cv under ticker_mu, a leaf pair built at start and
 * destroyed after the join, taken alone or below the runtime lock. */

#include "runtime_internal.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/* ---- time ---- */

/* An absolute CLOCK_MONOTONIC time ms from now, for a condition variable
 * built on that clock. A negative ms is now */
struct timespec geas_rt_monotonic_after(int64_t ms) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    if (ms < 0) ms = 0;
    /* A wait past the far end of time_t waits until that end instead */
    int64_t secs = ms / 1000;
    if (secs > INT64_MAX - 1 - (int64_t)ts.tv_sec) {
        ts.tv_sec = (time_t)(INT64_MAX - 1);
        return ts;
    }
    ts.tv_sec += (time_t)secs;
    ts.tv_nsec += (long)(ms % 1000) * 1000000L;
    ts.tv_sec += ts.tv_nsec / 1000000000L;
    ts.tv_nsec %= 1000000000L;
    return ts;
}

int geas_rt_cond_init_monotonic(pthread_cond_t* cv) {
    pthread_condattr_t attr;
    if (pthread_condattr_init(&attr) != 0) return -1;
    int rc = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    if (rc == 0) rc = pthread_cond_init(cv, &attr);
    pthread_condattr_destroy(&attr);
    return rc;
}

/* ---- the ticker ---- */

static void* ticker_main(void* arg) {
    GeasRuntime* rt = arg;
    pthread_mutex_lock(&rt->ticker_mu);
    while (!rt->ticker_stop) {
        struct timespec until = geas_rt_monotonic_after(rt->ticker_ms);
        int rc = 0;
        while (!rt->ticker_stop && rc == 0)
            rc = pthread_cond_timedwait(&rt->ticker_cv, &rt->ticker_mu, &until);
        if (rt->ticker_stop) break;
        if (rc != ETIMEDOUT)
            fprintf(stderr, "[libgeasrt] ticker wait failed: %s\n", strerror(rc));
        pthread_mutex_unlock(&rt->ticker_mu);
        GeasStatus st = geas_runtime_tick(rt);
        if (st != GEAS_OK) fprintf(stderr, "[libgeasrt] ticker tick failed: %d\n", st);
        pthread_mutex_lock(&rt->ticker_mu);
    }
    pthread_mutex_unlock(&rt->ticker_mu);
    return NULL;
}

/* Builds the ticker's lock pair and thread. Under the runtime lock, which
 * the new thread never takes while it holds ticker_mu */
static GeasStatus ticker_spawn(GeasRuntime* rt, uint32_t interval_ms) {
    if (pthread_mutex_init(&rt->ticker_mu, NULL) != 0) return GEAS_ERR_OOM;
    if (geas_rt_cond_init_monotonic(&rt->ticker_cv) != 0) {
        pthread_mutex_destroy(&rt->ticker_mu);
        return GEAS_ERR_OOM;
    }
    rt->ticker_ms = interval_ms;
    rt->ticker_stop = 0;
    if (pthread_create(&rt->ticker, NULL, ticker_main, rt) != 0) {
        pthread_cond_destroy(&rt->ticker_cv);
        pthread_mutex_destroy(&rt->ticker_mu);
        return GEAS_ERR_OOM;
    }
    return GEAS_OK;
}

GeasStatus geas_runtime_start_ticker(GeasRuntime* rt, uint32_t interval_ms) {
    if (!rt || interval_ms == 0) return GEAS_ERR_TYPE;
    pthread_mutex_lock(&rt->lock);
    GeasStatus st = GEAS_ERR_STATE;
    if (!rt->ticker_running && !rt->ticker_stopping) st = ticker_spawn(rt, interval_ms);
    if (st == GEAS_OK) rt->ticker_running = 1;
    pthread_mutex_unlock(&rt->lock);
    return st;
}

/* The stop joins the ticker thread, so it is refused before anything moves
 * on that thread itself, from a hook or a remedy a tick ran, and on a thread
 * holding an instance lock, which a tick in progress may be waiting for. The
 * lock pair is destroyed only once the join succeeded */
GeasStatus geas_runtime_stop_ticker(GeasRuntime* rt) {
    if (!rt) return GEAS_ERR_TYPE;
    if (geas_rt_holds_instance()) return GEAS_ERR_STATE;
    pthread_mutex_lock(&rt->lock);
    if (!rt->ticker_running || rt->ticker_stopping ||
        pthread_equal(rt->ticker, pthread_self())) {
        pthread_mutex_unlock(&rt->lock);
        return GEAS_ERR_STATE;
    }
    rt->ticker_stopping = 1;
    pthread_mutex_lock(&rt->ticker_mu);
    rt->ticker_stop = 1;
    pthread_cond_broadcast(&rt->ticker_cv);
    pthread_mutex_unlock(&rt->ticker_mu);
    pthread_t thread = rt->ticker;
    pthread_mutex_unlock(&rt->lock);
    /* The thread may be inside a tick, which takes the runtime lock */
    int rc = pthread_join(thread, NULL);
    if (rc != 0) {
        fprintf(stderr, "[libgeasrt] ticker join failed: %s\n", strerror(rc));
        return GEAS_ERR_STATE;
    }
    pthread_mutex_lock(&rt->lock);
    pthread_cond_destroy(&rt->ticker_cv);
    pthread_mutex_destroy(&rt->ticker_mu);
    rt->ticker_running = 0;
    rt->ticker_stopping = 0;
    pthread_mutex_unlock(&rt->lock);
    return GEAS_OK;
}

int geas_rt_on_ticker(GeasRuntime* rt) {
    pthread_mutex_lock(&rt->lock);
    int is_ticker = rt->ticker_running && pthread_equal(rt->ticker, pthread_self());
    pthread_mutex_unlock(&rt->lock);
    return is_ticker;
}

void geas_rt_ticker_shutdown(GeasRuntime* rt) {
    pthread_mutex_lock(&rt->lock);
    int is_running = rt->ticker_running;
    pthread_mutex_unlock(&rt->lock);
    if (is_running) geas_runtime_stop_ticker(rt);
}
