// The partial result over the latches. An item is a named subcontract or a
// loose pledge, in descriptor order, named subcontracts first; an anonymous
// subcontract groups its pledges for the policy and is no item
#include "partial.hpp"

#include <cstring>

#include "core.hpp"
#include "values.hpp"

namespace geas::rt {

namespace {

GeasItemState subItemState(const GeasContract* c, uint32_t s) {
    if (subAll(c, s, PledgeFulfilled)) return GEAS_ITEM_FULFILLED;
    if (subAll(c, s, PledgeBroken)) return GEAS_ITEM_BROKEN;
    return GEAS_ITEM_PENDING;
}

GeasItemState looseItemState(const GeasContract* c, uint32_t i) {
    if (!c->pledgeState) return GEAS_ITEM_PENDING;
    if (c->pledgeState[i] == PledgeFulfilled) return GEAS_ITEM_FULFILLED;
    if (c->pledgeState[i] == PledgeBroken) return GEAS_ITEM_BROKEN;
    return GEAS_ITEM_PENDING;
}

// Counts the items reading k and captures the want-th one's name
size_t partialScan(const GeasContract* c, GeasItemState k, size_t want, const char** name) {
    const GeasContractDesc& d = *c->desc;
    size_t n = 0;
    for (uint32_t s = 0; s < d.nsubs; s++) {
        if (!d.subs || !d.subs[s] || subItemState(c, s) != k) continue;
        if (name && n == want) *name = d.subs[s];
        n++;
    }
    for (uint32_t i = 0; i < d.npledges; i++) {
        if (!isPledgeLoose(d, i) || looseItemState(c, i) != k) continue;
        if (name && n == want) *name = d.pledges[i].name;
        n++;
    }
    return n;
}

// The item names reading k as a List of String on owner's heap
Status namesValue(GeasContract* c, GeasContract* owner, GeasItemState k, GeasValue& out) {
    size_t n = partialScan(c, k, 0, nullptr);
    GeasValue* data = nullptr;
    if (n > 0) {
        data = reinterpret_cast<GeasValue*>(instanceBytes(owner, n * sizeof(GeasValue)));
        if (!data) return Status::OOM;
        memset(static_cast<void*>(data), 0, n * sizeof(GeasValue));
    }
    for (size_t i = 0; i < n; i++) {
        const char* name = nullptr;
        partialScan(c, k, i, &name);
        if (!name) return Status::Name;
        data[i] = stringCopy(owner, reinterpret_cast<const uint8_t*>(name), strlen(name));
        if (!data[i].as.s.ptr && name[0]) return Status::OOM;
    }
    out = GeasValue{};
    out.ty = GEAS_TY_LIST;
    out.as.list.data = data;
    out.as.list.len = n;
    out.as.list.cap = n;
    out.as.list.elem_ty = GEAS_TY_STRING;
    return Status::Ok;
}

Status recordFields(GeasContract* c, GeasContract* owner, GeasValue* fields) {
    fields[0] = geas_state_value(c);
    Status st = namesValue(c, owner, GEAS_ITEM_FULFILLED, fields[1]);
    if (st == Status::Ok) st = namesValue(c, owner, GEAS_ITEM_PENDING, fields[2]);
    if (st == Status::Ok) st = namesValue(c, owner, GEAS_ITEM_BROKEN, fields[3]);
    return st;
}

}  // namespace

size_t partialCount(GeasContract* c, GeasItemState k) {
    InstanceGuard guard(c);
    tick(c);
    return partialScan(c, k, 0, nullptr);
}

const char* partialName(GeasContract* c, GeasItemState k, size_t i) {
    const char* name = nullptr;
    InstanceGuard guard(c);
    tick(c);
    partialScan(c, k, i, &name);
    return name;
}

size_t partialErrorCount(GeasContract* c) {
    size_t n = 0;
    InstanceGuard guard(c);
    tick(c);
    for (uint32_t i = 0; c->pledgeState && i < c->desc->npledges; i++) {
        if (c->pledgeState[i] == PledgeBroken) n++;
    }
    return n;
}

Status partialError(GeasContract* c, size_t i, const char** name, const GeasValue** err) {
    InstanceGuard guard(c);
    tick(c);
    size_t n = 0;
    for (uint32_t p = 0; c->pledgeState && p < c->desc->npledges; p++) {
        if (c->pledgeState[p] != PledgeBroken) continue;
        if (n++ != i) continue;
        if (name) *name = c->desc->pledges[p].name;
        if (err) *err = &c->pledgeErr[p];
        return Status::Ok;
    }
    return Status::Name;
}

// The builtin record state, fulfilled, pending, broken on owner's heap
Status partialValue(GeasContract* c, GeasContract* owner, GeasValue* out) {
    *out = GeasValue{};
    InstanceGuard guard(c);
    tick(c);
    auto* fields = reinterpret_cast<GeasValue*>(instanceBytes(owner, 4 * sizeof(GeasValue)));
    if (!fields) return Status::OOM;
    memset(static_cast<void*>(fields), 0, 4 * sizeof(GeasValue));
    Status st = recordFields(c, owner, fields);
    if (st != Status::Ok) return st;
    out->ty = GEAS_TY_RECORD;
    out->as.list.data = fields;
    out->as.list.len = 4;
    out->as.list.cap = 4;
    out->as.list.elem_ty = 0;
    return Status::Ok;
}

// A pledge's own mark, or any member's for a subcontract name
bool partialLapsed(GeasContract* c, const char* name) {
    InstanceGuard guard(c);
    tick(c);
    const GeasContractDesc& d = *c->desc;
    for (uint32_t i = 0; i < d.npledges; i++) {
        if (strcmp(d.pledges[i].name, name) == 0) return c->flow.pledgeLapsed[i] != 0;
    }
    for (uint32_t s = 0; s < d.nsubs; s++) {
        if (!d.subs || !d.subs[s] || strcmp(d.subs[s], name) != 0) continue;
        for (uint32_t i = 0; i < d.npledges; i++) {
            if (d.pledges[i].sub == static_cast<int32_t>(s) && c->flow.pledgeLapsed[i]) return true;
        }
    }
    return false;
}

bool termLapsed(GeasContract* c) {
    InstanceGuard guard(c);
    tick(c);
    return c->flow.termLapsed != 0;
}

}  // namespace geas::rt
