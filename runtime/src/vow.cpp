// The vows of an instance: bound at sign from the overrides and the
// declared defaults, each deep copied onto the heap and held to its declared
// type, and read back through geas_vow_ref as a borrowed pointer
#include <cstdlib>
#include <cstring>

#include "conform.hpp"
#include "contract.hpp"
#include "owned.hpp"
#include "values.hpp"

namespace geas::rt {

namespace {

const GeasVowDesc* findVowDesc(const GeasContractDesc& d, const char* name) {
    for (uint32_t i = 0; i < d.nvows; i++) {
        if (strcmp(d.vows[i].name, name) == 0) return &d.vows[i];
    }
    return nullptr;
}

// A vow is a value locked at sign; an instance handle is neither
Status copyVowValue(GeasContract* c, const GeasValue& src, GeasValue& dst) {
    if (src.ty == GEAS_TY_INSTANCE) return Status::Type;
    return deepCopy(c, src, dst);
}

Status bindOverrides(GeasContract* c, const GeasVowBinding* vows, size_t nvows, uint8_t* bound) {
    const GeasContractDesc& d = *c->desc;
    for (size_t i = 0; i < nvows; i++) {
        if (!vows[i].name) return Status::Name;
        const GeasVowDesc* vd = findVowDesc(d, vows[i].name);
        if (!vd) return Status::Name;
        if (vows[i].value.ty != vd->ty) return Status::Type;
        size_t slot = static_cast<size_t>(vd - d.vows);
        Status st = copyVowValue(c, vows[i].value, c->vowVals[slot]);
        if (st != Status::Ok) return st;
        bound[slot] = 1;
    }
    return Status::Ok;
}

}  // namespace

// The overrides first, a default for every vow left, then every vow held to
// its declared type in the copy the instance keeps
Status bindVows(GeasContract* c, const GeasVowBinding* vows, size_t nvows) {
    const GeasContractDesc& d = *c->desc;
    if (d.nvows == 0) return nvows == 0 ? Status::Ok : Status::Name;
    uint64_t bytes = static_cast<uint64_t>(d.nvows) * sizeof(GeasValue);
    c->vowVals = reinterpret_cast<GeasValue*>(instanceBytes(c, bytes));
    if (!c->vowVals) return Status::OOM;
    memset(static_cast<void*>(c->vowVals), 0, static_cast<size_t>(bytes));
    Owned<uint8_t> bound(static_cast<uint8_t*>(calloc(d.nvows, 1)));
    if (!bound) return Status::OOM;
    Status st = bindOverrides(c, vows, nvows, bound.get());
    for (uint32_t j = 0; st == Status::Ok && j < d.nvows; j++) {
        if (bound[j]) continue;
        if (!d.vows[j].has_default) st = Status::Unbound;
        else st = copyVowValue(c, d.vows[j].default_value, c->vowVals[j]);
    }
    for (uint32_t j = 0; st == Status::Ok && j < d.nvows; j++) st = checkVow(d, j, c->vowVals[j]);
    return st;
}

const GeasValue* vowRef(GeasContract* c, const char* name) {
    InstanceGuard guard(c);
    if (!c->vowVals) return nullptr;
    const GeasVowDesc* vd = findVowDesc(*c->desc, name);
    return vd ? &c->vowVals[vd - c->desc->vows] : nullptr;
}

}  // namespace geas::rt
