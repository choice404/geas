// The registrar's check of the type table, so the walk can trust every index
// it follows. A kid that points back at its own node or an ancestor is a
// recursive type and legal; ntypes 0 is a descriptor with no table
#include "desc.hpp"
#include "values.hpp"

namespace geas::rt {

namespace {

bool indexOk(const GeasContractDesc& d, uint32_t i) {
    return i < d.ntypes;
}

bool slotOk(const GeasContractDesc& d, uint32_t i) {
    return i == GEAS_NO_TYPE || indexOk(d, i);
}

bool indicesOk(const GeasContractDesc& d, const uint32_t* xs, uint32_t n) {
    if (n > 0 && !xs) return false;
    for (uint32_t i = 0; i < n; i++) {
        if (!indexOk(d, xs[i])) return false;
    }
    return true;
}

// The kid count a tag carries, -1 for any count
int64_t kidsFor(uint32_t tag) {
    switch (tag) {
    case GEAS_TY_LIST:
    case GEAS_TY_OPTION: return 1;
    case GEAS_TY_MAP:
    case GEAS_TY_RESULT: return 2;
    case GEAS_TY_TUPLE:
    case GEAS_TY_RECORD: return -1;
    default: return 0;
    }
}

bool sumOk(const GeasContractDesc& d, const GeasTypeNode& n) {
    if (n.nkids != 0 || n.nvariants == 0 || !n.variants) return false;
    for (uint32_t v = 0; v < n.nvariants; v++) {
        if (!indicesOk(d, n.variants[v].fields, n.variants[v].nfields)) return false;
    }
    return true;
}

// No table spells an instance or a pledge reference
bool nodeOk(const GeasContractDesc& d, const GeasTypeNode& n) {
    if (!tagCrosses(n.tag)) return false;
    if (n.tag == GEAS_TY_SUM) return sumOk(d, n);
    if (n.nvariants != 0) return false;
    int64_t want = kidsFor(n.tag);
    if (want >= 0 && n.nkids != static_cast<uint32_t>(want)) return false;
    if (!indicesOk(d, n.kids, n.nkids)) return false;
    if (n.tag == GEAS_TY_MAP && !tagKeyable(d.types[n.kids[0]].tag)) return false;
    return true;
}

bool itemOk(const GeasContractDesc& d, const GeasItemTypes& it, uint32_t nparams) {
    if (it.nparams != nparams) return false;
    if (nparams > 0 && !it.params) return false;
    for (uint32_t i = 0; i < nparams; i++) {
        if (!slotOk(d, it.params[i])) return false;
    }
    return slotOk(d, it.ret);
}

bool itemsOk(const GeasContractDesc& d) {
    if (d.npledges > 0 && !d.item_types) return false;
    for (uint32_t i = 0; i < d.npledges; i++) {
        const GeasItemTypes& it = d.item_types[i];
        if (!itemOk(d, it, d.pledges[i].nargs)) return false;
        if (isSignal(d, i) && it.ret != GEAS_NO_TYPE) return false;
    }
    return true;
}

bool vowsOk(const GeasContractDesc& d) {
    if (d.nvows > 0 && !d.vow_types) return false;
    for (uint32_t j = 0; j < d.nvows; j++) {
        uint32_t t = d.vow_types[j];
        if (!slotOk(d, t)) return false;
        if (t != GEAS_NO_TYPE && d.types[t].tag != d.vows[j].ty) return false;
    }
    return true;
}

bool remediesOk(const GeasContractDesc& d) {
    if (d.nremedies > 0 && !d.remedy_types) return false;
    for (uint32_t r = 0; r < d.nremedies; r++) {
        uint32_t nparams = d.remedies[r].has_param ? 1 : 0;
        if (!itemOk(d, d.remedy_types[r], nparams)) return false;
    }
    return true;
}

}  // namespace

Status validateTypes(const GeasContractDesc& d) {
    if (d.ntypes == 0) return Status::Ok;
    if (!d.types || d.ntypes == GEAS_NO_TYPE) return Status::Type;
    for (uint32_t i = 0; i < d.ntypes; i++) {
        if (!nodeOk(d, d.types[i])) return Status::Type;
    }
    if (!itemsOk(d) || !vowsOk(d) || !remediesOk(d)) return Status::Type;
    return Status::Ok;
}

}  // namespace geas::rt
