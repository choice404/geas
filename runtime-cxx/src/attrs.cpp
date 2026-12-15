// Declared attributes: the registrar's check of the table and the reads a
// host makes before sign and on every instance. Every row borrows immutable
// module storage until shutdown
#include "attrs.hpp"

#include <cstring>

#include "desc.hpp"
#include "runtime.hpp"

namespace geas::rt {

namespace {

bool ownerValid(const GeasContractDesc& d, const GeasAttrDesc& a) {
    switch (a.owner) {
    case GEAS_ATTR_CONTRACT:
        return a.owner_index == 0;
    case GEAS_ATTR_SUBCONTRACT:
        return a.owner_index < d.nsubs && d.subs;
    case GEAS_ATTR_PLEDGE:
    case GEAS_ATTR_SIGNAL:
        if (a.owner_index >= d.npledges || !d.pledges) return false;
        return isSignal(d, a.owner_index) == (a.owner == GEAS_ATTR_SIGNAL);
    case GEAS_ATTR_REMEDY:
        return a.owner_index < d.nremedies && d.remedies;
    default:
        return false;
    }
}

bool valueValid(const GeasValue& v) {
    switch (v.ty) {
    case GEAS_TY_INT:
    case GEAS_TY_FLOAT:
        return true;
    case GEAS_TY_BOOL:
        return v.as.b <= 1;
    case GEAS_TY_STRING:
        return !(v.as.s.len && !v.as.s.ptr);
    default:
        return false;
    }
}

const char* ownerName(const GeasContractDesc& d, const GeasAttrDesc& a) {
    switch (a.owner) {
    case GEAS_ATTR_CONTRACT: return d.name;
    case GEAS_ATTR_SUBCONTRACT: return d.subs[a.owner_index];
    case GEAS_ATTR_PLEDGE:
    case GEAS_ATTR_SIGNAL: return d.pledges[a.owner_index].name;
    case GEAS_ATTR_REMEDY: return d.remedies[a.owner_index].name;
    default: return nullptr;
    }
}

struct AttrOwner {
    uint32_t owner;
    uint32_t index;
};

// The owner a member name selects, the contract itself for nullptr: a pledge
// or signal first, then a named subcontract, then a remedy
Result<AttrOwner> ownerOf(const GeasContractDesc& d, const char* item) {
    if (!item) return AttrOwner{GEAS_ATTR_CONTRACT, 0};
    for (uint32_t i = 0; i < d.npledges; i++) {
        if (strcmp(d.pledges[i].name, item) != 0) continue;
        return AttrOwner{isSignal(d, i) ? uint32_t{GEAS_ATTR_SIGNAL} : uint32_t{GEAS_ATTR_PLEDGE}, i};
    }
    for (uint32_t i = 0; i < d.nsubs; i++) {
        if (!d.subs || !d.subs[i] || strcmp(d.subs[i], item) != 0) continue;
        return AttrOwner{GEAS_ATTR_SUBCONTRACT, i};
    }
    for (uint32_t i = 0; i < d.nremedies; i++) {
        if (strcmp(d.remedies[i].name, item) != 0) continue;
        return AttrOwner{GEAS_ATTR_REMEDY, i};
    }
    return Fail(Status::Name);
}

}  // namespace

Status validateAttrs(const GeasContractDesc& d) {
    if (d.nattrs && !d.attrs) return Status::Type;
    for (uint32_t i = 0; i < d.nattrs; i++) {
        const GeasAttrDesc& a = d.attrs[i];
        if (!a.name || a.value.tag || !ownerValid(d, a)) return Status::Type;
        if (!valueValid(a.value)) return Status::Type;
    }
    return Status::Ok;
}

const GeasContractDesc* attrContract(GeasRuntime& rt, const char* name) {
    rt.lock.lock();
    const GeasContractDesc* d = findDesc(rt, name);
    rt.lock.unlock();
    return d;
}

Status attrAt(const GeasContractDesc& d, size_t index, GeasAttrInfo* out) {
    if (index >= d.nattrs) return Status::Name;
    const GeasAttrDesc& a = d.attrs[index];
    out->owner = a.owner;
    out->owner_name = ownerName(d, a);
    out->key = a.name;
    out->value = &a.value;
    return Status::Ok;
}

Status attrFind(const GeasContractDesc& d, const char* item, const char* key,
                const GeasValue** out) {
    Result<AttrOwner> owner = ownerOf(d, item);
    if (!owner) return owner.error();
    for (uint32_t i = 0; i < d.nattrs; i++) {
        const GeasAttrDesc& a = d.attrs[i];
        if (a.owner != owner->owner || a.owner_index != owner->index) continue;
        if (strcmp(a.name, key) != 0) continue;
        *out = &a.value;
        return Status::Ok;
    }
    return Status::Ok;
}

}  // namespace geas::rt
