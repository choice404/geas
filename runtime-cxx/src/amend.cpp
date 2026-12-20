// The amends block applied to a fresh instance built for version M, the C
// runtime's amend.c: the image amendrow.cpp decoded is mapped through the
// block's tables in its fixed order, each step landing on the unpublished
// instance or answering a status the caller discards the instance on
#include <cstdlib>
#include <cstring>

#include "amend.hpp"
#include "clock.hpp"
#include "conform.hpp"
#include "core.hpp"
#include "course.hpp"
#include "desc.hpp"
#include "owned.hpp"
#include "park.hpp"
#include "values.hpp"

namespace geas::rt {

namespace {

// The row's frame is kept when the row has one, the block does not restart
// the course, and M has a course to keep it in
bool frameKept(const GeasContract* c, const GeasAmendDesc& a, const AmendImage& img) {
    return img.hasFrame && !a.restart_course && c->course;
}

// Step 1. A frame written by a course other than the one the block names is
// refused, and so is a frame kept for a course that changed. A kept frame
// must fit M's slots and its together must name M's pledges
Status checkCourse(const GeasContract* c, const GeasAmendDesc& a, const AmendImage& img) {
    if (img.hasFrame && img.courseHash != a.from_course_hash) return Status::Version;
    if (!frameKept(c, a, img)) return Status::Ok;
    if (c->desc->course_hash != img.courseHash) return Status::Version;
    if (img.frame.nslots != c->course->frame.nslots) return Status::Type;
    for (uint32_t i = 0; i < img.njoin; i++) {
        int32_t j = a.item_map[img.join[i].item];
        if (j < 0 || isSignal(*c->desc, static_cast<uint32_t>(j))) return Status::Type;
    }
    return Status::Ok;
}

// ---- the vows ----

// A deep copy onto the instance, refusing an instance handle the way sign
// refuses one in a vow
Status vowCopy(GeasContract* c, const GeasValue& src, GeasValue& dst) {
    if (src.ty == GEAS_TY_INSTANCE) return Status::Type;
    GeasValue from = src;
    return deepCopy(c, from, dst);
}

// The carried vows, then M's defaults. isSet marks the slots filled
Status carryVows(GeasContract* c, const GeasAmendDesc& a, const AmendImage& img, uint8_t* isSet) {
    const GeasContractDesc& d = *c->desc;
    for (uint32_t i = 0; i < a.nold_vows; i++) {
        int32_t j = a.vow_map[i];
        if (j < 0) continue;
        if (img.vows[i].ty != d.vows[j].ty) return Status::Type;
        c->vowVals[j] = img.vows[i];
        isSet[j] = 1;
    }
    for (uint32_t j = 0; j < d.nvows; j++) {
        if (isSet[j] || !d.vows[j].has_default) continue;
        Status st = vowCopy(c, d.vows[j].default_value, c->vowVals[j]);
        if (st != Status::Ok) return st;
        isSet[j] = 1;
    }
    return Status::Ok;
}

// vows_fn, then a deep copy of every slot it wrote, so nothing the instance
// reads aliases the module or the caller after the resume
Status runVowsFn(GeasContract* c, const GeasAmendDesc& a, const AmendImage& img, uint8_t* isSet,
                 GeasValue* before) {
    uint32_t n = c->desc->nvows;
    memcpy(static_cast<void*>(before), c->vowVals, n * sizeof(GeasValue));
    Status st = fromC(a.vows_fn(c, img.vows, a.nold_vows, c->vowVals, n));
    if (st != Status::Ok) return st;
    for (uint32_t j = 0; j < n; j++) {
        if (memcmp(&before[j], &c->vowVals[j], sizeof(GeasValue)) == 0) continue;
        Status copied = vowCopy(c, c->vowVals[j], c->vowVals[j]);
        if (copied != Status::Ok) return copied;
        isSet[j] = 1;
    }
    return Status::Ok;
}

Status vowsSettled(GeasContract* c, const uint8_t* isSet) {
    const GeasContractDesc& d = *c->desc;
    for (uint32_t j = 0; j < d.nvows; j++) {
        if (!isSet[j]) return Status::Unbound;
        if (c->vowVals[j].ty != d.vows[j].ty) return Status::Type;
        Status st = checkVow(d, j, c->vowVals[j]);
        if (st != Status::Ok) return st;
    }
    return Status::Ok;
}

// Step 2. A slot nothing filled is GEAS_ERR_UNBOUND, a slot of another type
// than M declares, at its top level or anywhere inside it, GEAS_ERR_TYPE
Status amendVows(GeasContract* c, const GeasAmendDesc& a, const AmendImage& img) {
    const GeasContractDesc& d = *c->desc;
    if (d.nvows == 0) return Status::Ok;
    c->vowVals = reinterpret_cast<GeasValue*>(instanceBytes(c, d.nvows * sizeof(GeasValue)));
    Owned<uint8_t> isSet(allocZeroedArray<uint8_t>(d.nvows));
    Owned<GeasValue> before(static_cast<GeasValue*>(malloc(d.nvows * sizeof(GeasValue))));
    Status st = (c->vowVals && isSet && before) ? Status::Ok : Status::OOM;
    if (c->vowVals) memset(static_cast<void*>(c->vowVals), 0, d.nvows * sizeof(GeasValue));
    if (st == Status::Ok) st = carryVows(c, a, img, isSet.get());
    if (st == Status::Ok && a.vows_fn) st = runVowsFn(c, a, img, isSet.get(), before.get());
    if (st == Status::Ok) st = vowsSettled(c, isSet.get());
    return st;
}

// ---- latches, subcontracts, remedies ----

// Retry progress held to M's budget for item j: none when M gives the item
// no retry, a signal included, and never more attempts than M allows. The
// saved due time is kept, held to no later than now plus the delay M's term
// gives the next attempt
void carryRetry(GeasContract* c, uint32_t j, uint32_t attempts, int64_t dueMs, int64_t now) {
    const GeasTermDesc* t = pledgeTerm(*c->desc, j);
    if (!attempts || !t || t->retry_count == 0 || isSignal(*c->desc, j)) return;
    uint32_t kept = attempts < t->retry_count ? attempts : t->retry_count;
    int64_t bound = msAfter(now, retryDelay(*t, kept - 1));
    c->flow.retryAttempts[j] = kept;
    c->flow.retryDueMs[j] = dueMs < bound ? dueMs : bound;
}

// Step 4
void amendItems(GeasContract* c, const GeasAmendDesc& a, const AmendImage& img, int64_t now) {
    Flow& f = c->flow;
    for (uint32_t i = 0; i < a.nold_items; i++) {
        int32_t j = a.item_map[i];
        if (j < 0) continue;
        c->pledgeState[j] = img.latches[i];
        c->pledgeErr[j] = img.errs[i];
        if (!img.hasFlow) continue;
        f.pledgeEligibleMs[j] = img.eligibleMs[i];
        f.pledgeLapsed[j] = img.lapsed[i];
        f.latchSeq[j] = img.latchSeq[i];
        f.pledgeOk[j] = img.ok[i];
        f.pledgeOkSet[j] = img.okSet[i];
        carryRetry(c, static_cast<uint32_t>(j), img.retryAttempts[i], img.retryDueMs[i], now);
    }
}

// Step 5
void amendSubs(GeasContract* c, const GeasAmendDesc& a, const AmendImage& img) {
    for (uint32_t s = 0; s < a.nold_subs; s++) {
        int32_t t = a.sub_map[s];
        if (t < 0) continue;
        c->subTxn[t] = img.subtxn[s];
        if (img.hasFlow) c->flow.subEligibleMs[t] = img.subEligibleMs[s];
    }
}

// Step 6. A row with no workflow blob has no remedy records, every remedy
// reads idle
void amendRemedies(GeasContract* c, const GeasAmendDesc& a, const AmendImage& img) {
    if (!img.hasFlow) return;
    Flow& f = c->flow;
    for (uint32_t r = 0; r < a.nold_remedies; r++) {
        int32_t t = a.remedy_map[r];
        if (t < 0) continue;
        f.remedyState[t] = img.remedyState[r];
        f.remedyStatus[t] = img.remedyStatus[r];
        f.remedyLapsed[t] = img.remedyLapsed[r];
        f.remedyErr[t] = img.remedyErr[r];
    }
}

// Step 7. A fulfilled seed latches after every carried latch and carries no
// Ok value; a broken seed is a broken latch with no payload and no lapse
void amendSeeds(GeasContract* c, const GeasAmendDesc& a, const AmendImage& img) {
    for (uint32_t l = 0; l < a.nlatches; l++) {
        const GeasAmendLatch& seed = a.latches[l];
        if (seed.state == GEAS_AMEND_FULFILLED) {
            c->pledgeState[seed.item] = PledgeFulfilled;
            if (img.hasFlow) c->flow.latchSeq[seed.item] = ++c->flow.nextSeq;
        } else if (seed.state == GEAS_AMEND_BROKEN) {
            c->pledgeState[seed.item] = PledgeBroken;
        }
    }
}

// Steps 3 through 8. A row with no workflow blob rebuilds every stamp from
// the latches the way a plain resume of such a row does, over M's terms
Status amendFlow(GeasContract* c, const GeasAmendDesc& a, const AmendImage& img, int64_t now) {
    if (img.hasFlow) {
        c->flow.signedMs = img.signedMs;
        c->flow.termLapsed = img.termLapsed;
        c->flow.nextSeq = img.nextSeq;
    }
    amendItems(c, a, img, now);
    amendSubs(c, a, img);
    amendRemedies(c, a, img);
    amendSeeds(c, a, img);
    if (!img.hasFlow) return flowDecode(c, nullptr, 0, now);
    recheckEligible(c, now);
    return Status::Ok;
}

// ---- the course frame ----

Status amendJoin(Course* k, const GeasAmendDesc& a, const AmendImage& img) {
    if (img.njoin == 0) return Status::Ok;
    k->join = allocZeroedArray<JoinCall>(img.njoin);
    if (!k->join) return Status::OOM;
    k->joinStep = img.joinStep;
    k->joinN = img.njoin;
    for (uint32_t i = 0; i < img.njoin; i++) {
        const AmendCall& from = img.join[i];
        JoinCall& call = k->join[i];
        call.pledge = static_cast<uint32_t>(a.item_map[from.item]);
        if (!from.hasOutcome) continue;
        call.status = from.status;
        call.value = from.value;
        call.state = JoinDone;
        k->joinDone++;
    }
    return Status::Ok;
}

// Step 9. A kept frame enters M's course at its saved step with its slots,
// a together in flight naming M's pledges, and a fork in flight with its
// lanes where they stood. A dropped frame leaves M's
// course, when there is one, to start at step 0 with the fresh frame
Status amendCourse(GeasContract* c, const GeasAmendDesc& a, const AmendImage& img) {
    if (!frameKept(c, a, img)) return Status::Ok;
    Course* k = c->course;
    GeasCourseFrame& f = k->frame;
    f.step = img.frame.step;
    f.status = img.frame.status;
    f.wait_due_ms = img.frame.wait_due_ms;
    f.wait_step = img.frame.wait_step;
    if (f.nslots) memcpy(static_cast<void*>(f.slots), img.frame.slots, f.nslots * sizeof(GeasValue));
    k->state = img.courseState;
    k->isRestored = 1;
    // A fork in flight crosses as it stood, its lanes owe no pledge index
    Status st = forkRestore(k, img.fork);
    if (st != Status::Ok) return st;
    return amendJoin(k, a, img);
}

}  // namespace

const GeasAmendDesc* amendFind(const GeasContractDesc& d, int64_t version, uint64_t hash) {
    for (uint32_t i = 0; i < d.namends; i++) {
        const GeasAmendDesc& a = d.amends[i];
        if (static_cast<int64_t>(a.from_version) == version && a.from_shape_hash == hash) return &a;
    }
    return nullptr;
}

Status amendApply(GeasContract* c, const GeasAmendDesc& a, const GeasStoreParkRow& row,
                  int64_t now) {
    AmendImage img;
    Status st = amendDecode(c, a, row, img);
    if (st == Status::Ok) st = checkCourse(c, a, img);
    if (st == Status::Ok) st = amendVows(c, a, img);
    if (st == Status::Ok) st = amendFlow(c, a, img, now);
    if (st == Status::Ok) st = amendCourse(c, a, img);
    if (st == Status::Ok) c->amendedFrom = a.from_version;
    amendImageFree(img);
    return st;
}

}  // namespace geas::rt
