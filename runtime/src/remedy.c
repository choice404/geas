/* remedy.c: the undo. A remedy belongs to one pledge and runs when the
 * contract breaks after that pledge latched fulfilled, handed the pledge's Ok
 * value. Every road into a break comes through here: a matched break line,
 * a deadline or a contract term that ran out, and the host's own break. The
 * evaluator only decides; when it finds a remedy due it lands the contract
 * in Remedying, and geas_rt_remedy_drive, called by whoever moved the
 * instance, runs the pass and latches Broken.
 *
 * The pass runs on the thread that caused the break: the worker whose
 * fulfillment matched the break line, the caller whose tick saw a deadline
 * pass, or the host thread inside geas_contract_break. It runs the remedies
 * newest latch first, one at a time, each to its end once. A remedy a park
 * caught in flight, inside its body or in a retry delay, is owed again on
 * the resumed instance and runs at least once more, from its first attempt,
 * the rule every step keeps. A remedy that fails, by status,
 * by Err, or by running out its within, is recorded on the partial surface
 * and the pass moves on; nothing a remedy does stops the others.
 *
 * Locks. The pass holds the instance lock except across a remedy's retry
 * delay, where it lets go the way a pledge's retry does. While it is out, a
 * second thread sees Remedying, is refused fulfillment and signals, may park
 * the instance, and may call break, which waits on flow.remedy_cv for the
 * pass to end. flow.remedy_active marks the pass as owned so no second
 * thread starts one, and flow.break_pending carries a host break across the
 * pass so the reclaim happens exactly once, at the end, by the pass
 * itself. */

#include "runtime_internal.h"

#include <stdlib.h>
#include <string.h>

/* ---- dispatch ---- */

GeasStatus geas_rt_resolve_remedies(const GeasRuntime* rt,
                                  const GeasContractDesc* desc,
                                  GeasPledgeFn** fns_out) {
    *fns_out = NULL;
    if (desc->nremedies == 0) return GEAS_OK;
    GeasPledgeFn* fns = calloc(desc->nremedies, sizeof(GeasPledgeFn));
    if (!fns) return GEAS_ERR_OOM;
    for (uint32_t i = 0; i < desc->nremedies; i++) {
        GeasPledgeFn fn = geas_rt_find_binding(rt, &desc->remedies[i]);
        if (!fn) fn = desc->remedies[i].fn;
        if (!fn) fn = geas_rt_foreign_remedy(desc, i);
        if (!fn) {
            free(fns);
            return GEAS_ERR_UNBOUND;
        }
        fns[i] = fn;
    }
    *fns_out = fns;
    return GEAS_OK;
}

/* ---- what is due ---- */

/* Whether a pledge's writes sit in a transactional episode that did not
 * commit. Such a pledge needs no remedy: nothing it wrote is durable, the
 * rollback is its undo. An open episode has not committed yet and the break
 * rolls it back. Rollback has its own fate, including when all latches are
 * fulfilled. Older park rows used TXN_DONE for either closed fate, so those
 * rows count as committed only when every pledge latched fulfilled. An
 * episode that never opened, a contract with no store behind it, ran no
 * transaction at all and its pledges are undone the ordinary way. */
static int in_uncommitted_episode(const GeasContract* c, uint32_t pidx) {
    const GeasContractDesc* d = c->desc;
    int32_t s = d->pledges[pidx].sub;
    if (s < 0 || (uint32_t)s >= d->nsubs || !d->sub_flags || !c->sub_txn) return 0;
    if ((d->sub_flags[s] & GEAS_SUB_TRANSACTIONAL) == 0) return 0;
    if (c->sub_txn[s] == TXN_OPEN || c->sub_txn[s] == TXN_ROLLED_BACK) return 1;
    if (c->sub_txn[s] != TXN_DONE) return 0;
    return !geas_rt_sub_all(c, (uint32_t)s, PLEDGE_FULFILLED);
}

/* Whether remedy r is owed and not yet run: its pledge latched fulfilled and
 * it has not started. Under the instance lock. */
static int remedy_due(const GeasContract* c, uint32_t r) {
    if (c->flow.remedy_state[r] != REMEDY_IDLE) return 0;
    uint32_t target = c->desc->remedies[r].target;
    if (c->pledge_state[target] != PLEDGE_FULFILLED) return 0;
    return !in_uncommitted_episode(c, target);
}

/* The next remedy of the pass: among the ones due, the one whose pledge
 * latched last. Two remedies on one pledge run in declaration order. -1
 * when the pass is done. Under the instance lock. */
static int32_t next_remedy(const GeasContract* c) {
    const GeasContractDesc* d = c->desc;
    int32_t best = -1;
    uint32_t best_seq = 0;
    for (uint32_t r = 0; r < d->nremedies; r++) {
        if (!remedy_due(c, r)) continue;
        uint32_t seq = c->flow.latch_seq[d->remedies[r].target];
        if (best >= 0 && seq <= best_seq) continue;
        best = (int32_t)r;
        best_seq = seq;
    }
    return best;
}

/* Decided underneath a running body, the break always lands in Remedying,
 * due remedy or not: the body's own pledge has not latched yet and may owe a
 * remedy once it does, so what is due is settled when the outermost
 * fulfillment drives the pass, never before. */
GeasContractState geas_rt_break_state(const GeasContract* c) {
    if (c->flow.in_thunk > 0) return GEAS_REMEDYING;
    return next_remedy(c) >= 0 ? GEAS_REMEDYING : GEAS_BROKEN;
}

/* ---- one remedy ---- */

static void remedy_fail(GeasContract* c, uint32_t r, GeasStatus st,
                        const GeasValue* out, int lapsed) {
    GeasFlow* f = &c->flow;
    f->remedy_state[r] = REMEDY_FAILED;
    f->remedy_status[r] = (int32_t)st;
    f->remedy_lapsed[r] = (uint8_t)(lapsed ? 1 : 0);
    geas_rt_autopark_mark(c);
    memset(&f->remedy_err[r], 0, sizeof(GeasValue));
    if (st == GEAS_OK && out && geas_rt_is_err(out) && out->as.box) {
        f->remedy_err[r] = *(const GeasValue*)out->as.box;
    }
    geas_rt_event(c, GEAS_EVENT_REMEDY_FAILED, c->desc->remedies[r].name, c->state);
}

/* Waits one retry delay of a remedy with the instance lock released, never
 * past the remedy's own deadline. Returns 1 when the remedy may try again,
 * 0 when its within ran out. */
static int remedy_wait(GeasContract* c, const GeasTermDesc* t, int64_t started,
                       uint32_t attempt) {
    uint64_t delay = geas_rt_retry_delay(t, attempt);
    int64_t at = t->within_ms > 0 ? geas_rt_ms_after(started, t->within_ms) : INT64_MAX;
    /* Saturating, so a clock below zero or at either end of time reads the
     * time left as it is */
    uint64_t left = geas_rt_ms_until(at, geas_rt_now(c->rt));
    if (left == 0) return 0;
    if (left < delay) delay = left;
    if (delay > 0) {
        geas_rt_unlock(c);
        geas_rt_sleep(c->rt, delay);
        geas_rt_lock(c);
        if (c->flow.break_pending) geas_rt_event_cancel(c);
    }
    return geas_rt_now(c->rt) < at;
}

/* Calls the signed remedy binding with the instance lock held */
static GeasStatus call_remedy(GeasContract* c, uint32_t remedy,
                             const GeasValue* args, size_t nargs, GeasValue* out) {
    const GeasBinding* binding = geas_rt_instance_binding(c, &c->desc->remedies[remedy]);
    if (binding && binding->user_fn)
        return binding->user_fn(binding->user, c, args, nargs, out);
    return c->flow.remedy_fns[remedy](c, args, nargs, out);
}

/* Runs remedy r to its end: the body, and again while its retry term says
 * so. The argument is the pledge's Ok value, a struct copy the body may not
 * keep past its return. A remedy that takes that value and finds none, a
 * pledge fulfilled in a row parked before Ok values were kept, cannot be
 * handed one, so its body never runs and the failure is recorded as a type
 * error. A remedy's within bounds when an attempt may start; an attempt that
 * started in time lands its outcome. Under the instance lock, released
 * across delays. */
static void run_remedy(GeasContract* c, uint32_t r) {
    const GeasRemedyDesc* rd = &c->desc->remedies[r];
    GeasFlow* f = &c->flow;
    /* The host clock runs between remedies, before this one starts */
    int64_t started = geas_rt_now(c->rt);
    f->remedy_state[r] = REMEDY_RUNNING;
    geas_rt_autopark_mark(c);
    geas_rt_event(c, GEAS_EVENT_REMEDY_STARTED, rd->name, c->state);
    if (rd->has_param && !f->pledge_ok_set[rd->target]) {
        remedy_fail(c, r, GEAS_ERR_TYPE, NULL, 0);
        return;
    }
    /* An armed autopark records the remedy as running before its body, so
     * a crash inside the body resumes it owed and the pass runs it again. A
     * failed write is reported by the flush itself */
    (void)geas_rt_autopark_flush(c, NULL);
    GeasValue arg;
    memset(&arg, 0, sizeof(arg));
    if (rd->has_param) arg = f->pledge_ok[rd->target];
    size_t nargs = rd->has_param ? 1 : 0;
    /* The value handed in is held to the remedy's declared parameter; one
     * that does not conform fails the remedy before its body runs */
    if (nargs && geas_rt_check_remedy_arg(c, r, &arg) != GEAS_OK) {
        remedy_fail(c, r, GEAS_ERR_TYPE, NULL, 0);
        return;
    }
    for (uint32_t attempt = 0;; attempt++) {
        GeasValue out;
        memset(&out, 0, sizeof(out));
        f->in_thunk++;
        GeasStatus st = call_remedy(c, r, nargs ? &arg : NULL, nargs, &out);
        f->in_thunk--;
        /* An answer that does not conform to the declared return is this
         * attempt's GEAS_ERR_TYPE, and no Err payload of it is kept */
        if (st == GEAS_OK) st = geas_rt_check_remedy_return(c, r, &out);
        if (st == GEAS_ERR_TYPE) memset(&out, 0, sizeof(out));
        if (f->break_pending) geas_rt_event_cancel(c);
        if (st == GEAS_OK && !geas_rt_is_err(&out)) {
            f->remedy_state[r] = REMEDY_DONE;
            geas_rt_autopark_mark(c);
            geas_rt_event(c, GEAS_EVENT_REMEDY_DONE, rd->name, c->state);
            return;
        }
        if (!geas_rt_retryable(&rd->terms, attempt, st, &out)) {
            remedy_fail(c, r, st, &out, 0);
            return;
        }
        if (!remedy_wait(c, &rd->terms, started, attempt)) {
            remedy_fail(c, r, st, &out, 1);
            return;
        }
    }
}

/* ---- a resumed pass ---- */

/* A remedy the row caught in flight is owed again while the pass is open
 * and reads failed otherwise. Nothing else can reach the instance yet */
void geas_rt_remedy_settle(GeasContract* c) {
    GeasFlow* f = &c->flow;
    int is_pass_open = c->state == GEAS_REMEDYING;
    for (uint32_t r = 0; r < c->desc->nremedies; r++) {
        if (f->remedy_state[r] != REMEDY_RUNNING) continue;
        /* Owed again: the pass runs it from its first attempt */
        f->remedy_state[r] = is_pass_open ? REMEDY_IDLE : REMEDY_FAILED;
        f->remedy_status[r] = is_pass_open ? (int32_t)GEAS_OK : (int32_t)GEAS_ERR_STATE;
        f->remedy_lapsed[r] = 0;
        memset(&f->remedy_err[r], 0, sizeof(GeasValue));
    }
}

/* ---- the pass ---- */

/* The instance whose pass this thread runs, NULL elsewhere */
static __thread const GeasContract* t_pass;

int geas_rt_remedy_pass_here(const GeasContract* c) {
    return t_pass == c;
}

/* Runs every remedy still owed, then latches Broken, performs the reclaim a
 * host break left pending, and wakes whoever waits on the pass. Entered
 * only when the contract is Remedying and no thread owns the pass: a tick or
 * a break that arrives while the owner is out for a delay finds
 * remedy_active set and leaves the pass alone. A record resumed Remedying
 * has no owner, so its first tick lands here and finishes what the parked
 * pass still owed.
 *
 * The pass never starts underneath a running body. A pledge body that
 * breaks its own contract, by its own break call or through a nested
 * fulfillment that matched the break line, leaves the contract Remedying
 * and returns; the fulfillment it was running in latches its outcome and
 * then drives the pass, so the body's own pledge is undone with the rest. */
void geas_rt_remedy_drive(GeasContract* c) {
    GeasFlow* f = &c->flow;
    /* Nor while a lane of a fork is inside its function: the last lane to
     * end drives it */
    if (f->remedy_active || f->in_thunk > 0 || f->reclaimed || geas_rt_lanes_busy(c)) return;
    /* A published release hands the pass to whoever claims the row, so no
     * pass starts here; a release a body left pending is carried out now that
     * no body runs. A break noted first keeps its pass */
    if (geas_rt_release_published(c) && !f->break_pending) {
        if (f->release_pending) geas_rt_release_carry(c);
        return;
    }
    if (c->state == GEAS_REMEDYING || c->state == GEAS_BROKEN) {
        geas_rt_rollback_open(c);
    }
    if (c->state != GEAS_REMEDYING) {
        /* A host break made inside a body on a contract with no pass to
         * run, Fulfilled or already Broken, left only its reclaim behind. */
        if (f->break_pending) geas_rt_reclaim(c);
        return;
    }
    f->remedy_active = 1;
    f->remedy_owner = pthread_self();
    /* A host call waiting out a delivery stops at another thread's pass */
    geas_rt_delivery_wake(c);
    const GeasContract* outer_pass = t_pass;
    t_pass = c;
    for (;;) {
        int32_t r = next_remedy(c);
        if (r < 0) break;
        run_remedy(c, (uint32_t)r);
        if (next_remedy(c) < 0) break;
        /* Completed remedies form a snapshot boundary between bodies
         * The pass keeps ownership while another thread takes the lock */
        geas_rt_unlock(c);
        geas_rt_lock(c);
    }
    t_pass = outer_pass;
    f->remedy_active = 0;
    geas_rt_set_state(c, GEAS_BROKEN);
    if (f->break_pending) geas_rt_reclaim(c);
    else if (f->release_pending) geas_rt_release_carry(c);
    pthread_cond_broadcast(&f->remedy_cv);
    geas_rt_delivery_wake(c);
}

/* The host's break. A contract still Signed or Partial breaks like any
 * other, remedies first. A contract that Fulfilled met its terms, so nothing
 * is undone and the break only reclaims. A contract the policy already broke
 * ran its remedies then. A break that finds another thread's pass in
 * progress waits for it; called from inside a body on this instance, a
 * pledge's or a remedy's, it cannot run or wait out a pass underneath that
 * body, so it leaves the reclaim pending and the pass carries it out at its
 * end. Under the instance lock. */
GeasStatus geas_rt_break_explicit(GeasContract* c) {
    GeasFlow* f = &c->flow;
    if (c->state == GEAS_REMEDYING && f->remedy_active) {
        f->break_pending = 1;
        if (pthread_equal(f->remedy_owner, pthread_self()) || f->in_thunk > 0) {
            return GEAS_OK;
        }
        while (f->remedy_active) pthread_cond_wait(&f->remedy_cv, &c->mu);
        return GEAS_OK;
    }
    geas_rt_event_cancel(c);
    /* Inside a body the heap is in use: the frame the body reads lives on
     * it, and so it is while a lane of a fork runs. Nothing is reclaimed
     * here, whatever the state; the break is noted and the fulfillment the
     * body runs in, or the last lane to end, carries it out. */
    if (f->in_thunk > 0 || geas_rt_lanes_busy(c)) {
        if (c->state == GEAS_SIGNED || c->state == GEAS_PARTIAL) {
            geas_rt_set_state(c, geas_rt_break_state(c));
        }
        if (!f->reclaimed) f->break_pending = 1;
        return GEAS_OK;
    }
    if (c->state == GEAS_SIGNED || c->state == GEAS_PARTIAL) {
        geas_rt_set_state(c, geas_rt_break_state(c));
    }
    if (c->state == GEAS_REMEDYING) {
        f->break_pending = 1;
        geas_rt_remedy_drive(c);
        return GEAS_OK;
    }
    geas_rt_reclaim(c);
    return GEAS_OK;
}

/* ---- remedies on the partial surface ---- */

static int32_t find_remedy(const GeasContractDesc* d, const char* name) {
    for (uint32_t r = 0; r < d->nremedies; r++) {
        if (strcmp(d->remedies[r].name, name) == 0) return (int32_t)r;
    }
    return -1;
}

GeasRemedyState geas_remedy_state(GeasContract* c, const char* remedy_name) {
    if (!c || !remedy_name) return GEAS_REMEDY_IDLE;
    GeasRemedyState state = GEAS_REMEDY_IDLE;
    geas_rt_lock(c);
    geas_rt_tick(c);
    int32_t r = find_remedy(c->desc, remedy_name);
    if (r >= 0) state = (GeasRemedyState)c->flow.remedy_state[r];
    geas_rt_unlock(c);
    return state;
}

/* The descriptor index of the i-th failed remedy in declaration order, or -1
 * when fewer than i + 1 failed. Under the instance lock. */
static int32_t failed_remedy(const GeasContract* c, size_t i) {
    size_t n = 0;
    for (uint32_t r = 0; r < c->desc->nremedies; r++) {
        if (c->flow.remedy_state[r] != REMEDY_FAILED) continue;
        if (n == i) return (int32_t)r;
        n++;
    }
    return -1;
}

size_t geas_partial_remedy_count(GeasContract* c) {
    if (!c) return 0;
    size_t n = 0;
    geas_rt_lock(c);
    geas_rt_tick(c);
    for (uint32_t r = 0; r < c->desc->nremedies; r++) {
        if (c->flow.remedy_state[r] == REMEDY_FAILED) n++;
    }
    geas_rt_unlock(c);
    return n;
}

const char* geas_partial_remedy_name(GeasContract* c, size_t i) {
    if (!c) return NULL;
    const char* name = NULL;
    geas_rt_lock(c);
    geas_rt_tick(c);
    int32_t r = failed_remedy(c, i);
    if (r >= 0) name = c->desc->remedies[r].name;
    geas_rt_unlock(c);
    return name;
}

GeasStatus geas_partial_remedy_status(GeasContract* c, size_t i) {
    if (!c) return GEAS_ERR_TYPE;
    GeasStatus st = GEAS_ERR_NAME;
    geas_rt_lock(c);
    geas_rt_tick(c);
    int32_t r = failed_remedy(c, i);
    if (r >= 0) st = (GeasStatus)c->flow.remedy_status[r];
    geas_rt_unlock(c);
    return st;
}

int geas_partial_remedy_lapsed(GeasContract* c, size_t i) {
    if (!c) return 0;
    int lapsed = 0;
    geas_rt_lock(c);
    geas_rt_tick(c);
    int32_t r = failed_remedy(c, i);
    if (r >= 0) lapsed = c->flow.remedy_lapsed[r];
    geas_rt_unlock(c);
    return lapsed;
}

GeasStatus geas_partial_remedy_error(GeasContract* c, size_t i,
                                   const GeasValue** err) {
    if (!c) return GEAS_ERR_TYPE;
    GeasStatus st = GEAS_ERR_NAME;
    geas_rt_lock(c);
    geas_rt_tick(c);
    int32_t r = failed_remedy(c, i);
    if (r >= 0) {
        if (err) *err = &c->flow.remedy_err[r];
        st = GEAS_OK;
    }
    geas_rt_unlock(c);
    return st;
}
