// The workflow tables a sign holds a descriptor to before anything is built:
// every after names an item in range, a retry rides only a pledge that runs
// outside a transactional episode, and every remedy targets a pledge and
// carries no after
#include "desc.hpp"

namespace geas::rt {

namespace {

Status validateRefs(const GeasContractDesc& d, const GeasTermDesc& t) {
    if (t.nafter > 0 && !t.after) return Status::Type;
    for (uint32_t i = 0; i < t.nafter; i++) {
        const GeasItemRef& r = t.after[i];
        if (r.kind == GEAS_REF_PLEDGE && r.index < d.npledges) continue;
        if (r.kind == GEAS_REF_SUB && r.index < d.nsubs) continue;
        return Status::Type;
    }
    if (t.nretry_on > 0 && !t.retry_on) return Status::Type;
    return Status::Ok;
}

bool inTransactional(const GeasContractDesc& d, uint32_t i) {
    int32_t s = d.pledges[i].sub;
    if (s < 0 || static_cast<uint32_t>(s) >= d.nsubs || !d.sub_flags) return false;
    return (d.sub_flags[s] & GEAS_SUB_TRANSACTIONAL) != 0;
}

// A signal has no run to put in an episode and nothing to retry, and a
// retry inside an episode would split one all or nothing run in two
Status validatePledge(const GeasContractDesc& d, uint32_t i) {
    bool isSignalItem = false;
    if (d.pledge_kinds) {
        if (d.pledge_kinds[i] > GEAS_KIND_SIGNAL) return Status::Type;
        isSignalItem = d.pledge_kinds[i] == GEAS_KIND_SIGNAL;
    }
    if (isSignalItem && inTransactional(d, i)) return Status::Type;
    const GeasTermDesc* t = pledgeTerm(d, i);
    if (!t) return Status::Ok;
    Status st = validateRefs(d, *t);
    if (st != Status::Ok) return st;
    if (t->retry_count == 0) return Status::Ok;
    if (isSignalItem || inTransactional(d, i)) return Status::Type;
    return Status::Ok;
}

Status validateRemedy(const GeasContractDesc& d, uint32_t r) {
    const GeasRemedyDesc& rd = d.remedies[r];
    if (!rd.name) return Status::Type;
    if (rd.target >= d.npledges) return Status::Type;
    if (isSignal(d, rd.target)) return Status::Type;
    if (rd.terms.nafter > 0) return Status::Type;
    if (rd.terms.nretry_on > 0 && !rd.terms.retry_on) return Status::Type;
    return Status::Ok;
}

}  // namespace

Status validateWorkflow(const GeasContractDesc& d) {
    for (uint32_t i = 0; i < d.npledges; i++) {
        Status st = validatePledge(d, i);
        if (st != Status::Ok) return st;
    }
    for (uint32_t s = 0; d.sub_terms && s < d.nsubs; s++) {
        Status st = validateRefs(d, d.sub_terms[s]);
        if (st != Status::Ok) return st;
        if (d.sub_terms[s].retry_count > 0) return Status::Type;
    }
    if (d.nremedies > 0 && !d.remedies) return Status::Type;
    for (uint32_t r = 0; r < d.nremedies; r++) {
        Status st = validateRemedy(d, r);
        if (st != Status::Ok) return st;
    }
    return Status::Ok;
}

}  // namespace geas::rt
