// The walk of the checked boundary, bounded at GEAS_VALUE_MAX_DEPTH levels
// and GEAS_VALUE_MAX_NODES nodes, a shared substructure walked as the tree it
// unfolds to. The one allocation is the scratch of a large map's key sort
#include "conform.hpp"

#include <cstring>

#include "desc.hpp"
#include "values.hpp"

namespace geas::rt {

namespace {

bool scalarValid(uint32_t ch) {
    return ch <= 0x10FFFF && (ch < 0xD800 || ch > 0xDFFF);
}

// Only Option, Result, and a declared sum carry a tag
bool tagIsVariant(uint32_t ty) {
    return ty == GEAS_TY_OPTION || ty == GEAS_TY_RESULT || ty == GEAS_TY_SUM;
}

bool armPresent(const GeasValue& v) {
    return v.as.list.len == 0 || v.as.list.data != nullptr;
}

class Walk {
public:
    explicit Walk(const GeasContractDesc& d) : d_(d) {}
    Status value(uint32_t ty, const GeasValue& v, uint32_t depth);

private:
    const GeasTypeNode* nodeOf(uint32_t ty) const {
        if (ty == GEAS_NO_TYPE || ty >= d_.ntypes) return nullptr;
        return &d_.types[ty];
    }
    Status text(const GeasValue& v, bool isUTF8);
    Status slots(const uint32_t* kids, const GeasValue& v, uint32_t depth);
    Status list(const GeasTypeNode* n, const GeasValue& v, uint32_t depth);
    Status map(const GeasTypeNode* n, const GeasValue& v, uint32_t depth);
    Status sum(const GeasTypeNode* n, const GeasValue& v, uint32_t depth);
    Status option(const GeasTypeNode* n, const GeasValue& v, uint32_t depth);
    Status result(const GeasTypeNode* n, const GeasValue& v, uint32_t depth);

    const GeasContractDesc& d_;
    uint64_t nodes_ = 0;
};

Status Walk::text(const GeasValue& v, bool isUTF8) {
    if (v.as.s.len && !v.as.s.ptr) return Status::Type;
    if (isUTF8 && !utf8Valid(v.as.s.ptr, v.as.s.len)) return Status::Type;
    return Status::Ok;
}

// A tuple, a record, or a variant's fields, each against its own index, or
// held to the structural facts when kids is nullptr
Status Walk::slots(const uint32_t* kids, const GeasValue& v, uint32_t depth) {
    if (!armPresent(v)) return Status::Type;
    const auto* e = static_cast<const GeasValue*>(v.as.list.data);
    for (uint64_t i = 0; i < v.as.list.len; i++) {
        Status st = value(kids ? kids[i] : GEAS_NO_TYPE, e[i], depth + 1);
        if (st != Status::Ok) return st;
    }
    return Status::Ok;
}

Status Walk::list(const GeasTypeNode* n, const GeasValue& v, uint32_t depth) {
    if (!armPresent(v) || v.as.list.len > v.as.list.cap) return Status::Type;
    if (!tagCrosses(v.as.list.elem_ty)) return Status::Type;
    uint32_t elem = n ? n->kids[0] : GEAS_NO_TYPE;
    if (n && v.as.list.elem_ty != d_.types[elem].tag) return Status::Type;
    const auto* e = static_cast<const GeasValue*>(v.as.list.data);
    for (uint64_t i = 0; i < v.as.list.len; i++) {
        if (e[i].ty != v.as.list.elem_ty) return Status::Type;
        Status st = value(elem, e[i], depth + 1);
        if (st != Status::Ok) return st;
    }
    return Status::Ok;
}

Status Walk::map(const GeasTypeNode* n, const GeasValue& v, uint32_t depth) {
    if (!armPresent(v) || v.as.list.len % 2) return Status::Type;
    if (v.as.list.len > v.as.list.cap) return Status::Type;
    if (!tagKeyable(v.as.list.elem_ty)) return Status::Type;
    uint32_t key = n ? n->kids[0] : GEAS_NO_TYPE;
    uint32_t val = n ? n->kids[1] : GEAS_NO_TYPE;
    if (n && v.as.list.elem_ty != d_.types[key].tag) return Status::Type;
    const auto* e = static_cast<const GeasValue*>(v.as.list.data);
    for (uint64_t i = 0; i < v.as.list.len; i += 2) {
        if (e[i].ty != v.as.list.elem_ty) return Status::Type;
        Status st = value(key, e[i], depth + 1);
        if (st == Status::Ok) st = value(val, e[i + 1], depth + 1);
        if (st != Status::Ok) return st;
    }
    return mapKeysDistinct(e, v.as.list.len / 2);
}

Status Walk::sum(const GeasTypeNode* n, const GeasValue& v, uint32_t depth) {
    if (!n) return slots(nullptr, v, depth);
    if (v.tag >= n->nvariants) return Status::Type;
    const GeasTypeVariant& var = n->variants[v.tag];
    if (v.as.list.len != var.nfields) return Status::Type;
    return slots(var.fields, v, depth);
}

// None carries a nullptr box and nothing else; its box is never followed
Status Walk::option(const GeasTypeNode* n, const GeasValue& v, uint32_t depth) {
    if (v.tag > 1) return Status::Type;
    if (v.tag == 0) return v.as.box ? Status::Type : Status::Ok;
    if (!v.as.box) return Status::Type;
    return value(n ? n->kids[0] : GEAS_NO_TYPE, *static_cast<const GeasValue*>(v.as.box),
                 depth + 1);
}

// A Result arm of Unit may ride with no box, which the codec writes as a
// boxed Unit one level down, so that level must be one a park can write
Status Walk::result(const GeasTypeNode* n, const GeasValue& v, uint32_t depth) {
    if (v.tag > 1) return Status::Type;
    uint32_t inner = n ? n->kids[v.tag] : GEAS_NO_TYPE;
    if (!v.as.box) {
        if (depth + 1 >= GEAS_VALUE_MAX_DEPTH) return Status::Type;
        if (!n || d_.types[inner].tag == GEAS_TY_UNIT) return Status::Ok;
        return Status::Type;
    }
    return value(inner, *static_cast<const GeasValue*>(v.as.box), depth + 1);
}

Status Walk::value(uint32_t ty, const GeasValue& v, uint32_t depth) {
    if (depth >= GEAS_VALUE_MAX_DEPTH) return Status::Type;
    if (nodes_ >= GEAS_VALUE_MAX_NODES) return Status::OOM;
    nodes_++;
    const GeasTypeNode* n = nodeOf(ty);
    if (ty != GEAS_NO_TYPE && !n) return Status::Type;
    if (n && v.ty != n->tag) return Status::Type;
    if (v.tag != 0 && !tagIsVariant(v.ty)) return Status::Type;
    switch (v.ty) {
    case GEAS_TY_UNIT:
    case GEAS_TY_INT:
    case GEAS_TY_UINT:
    case GEAS_TY_FLOAT:
    case GEAS_TY_BYTE: return Status::Ok;
    case GEAS_TY_BOOL: return v.as.b <= 1 ? Status::Ok : Status::Type;
    case GEAS_TY_CHAR: return scalarValid(v.as.ch) ? Status::Ok : Status::Type;
    case GEAS_TY_STRING: return text(v, true);
    case GEAS_TY_BYTES: return text(v, false);
    case GEAS_TY_LIST: return list(n, v, depth);
    case GEAS_TY_MAP: return map(n, v, depth);
    case GEAS_TY_TUPLE:
    case GEAS_TY_RECORD:
        if (n && v.as.list.len != n->nkids) return Status::Type;
        return slots(n ? n->kids : nullptr, v, depth);
    case GEAS_TY_SUM: return sum(n, v, depth);
    case GEAS_TY_OPTION: return option(n, v, depth);
    case GEAS_TY_RESULT: return result(n, v, depth);
    // A pledge reference, an instance handle, or no tag at all
    default: return Status::Type;
    }
}

struct Outcome {
    uint32_t okTy;
    uint32_t errTy;
    bool isErrLegal;
};

// A Result splits into its arms; any other return is the Ok type itself and
// then no Err payload conforms
Outcome outcomeTypes(const GeasContractDesc& d, uint32_t ret) {
    Outcome o{ret, GEAS_NO_TYPE, true};
    if (ret == GEAS_NO_TYPE) return o;
    const GeasTypeNode& n = d.types[ret];
    if (n.tag == GEAS_TY_RESULT) return Outcome{n.kids[0], n.kids[1], true};
    o.isErrLegal = false;
    return o;
}

bool valueAbsent(const GeasValue& v) {
    static const GeasValue zero{};
    return memcmp(&v, &zero, sizeof(zero)) == 0;
}

}  // namespace

Status conformAt(const GeasContractDesc& d, uint32_t ty, const GeasValue& v, uint32_t depth) {
    Walk walk(d);
    return walk.value(ty, v, depth);
}

Status conform(const GeasContractDesc& d, uint32_t ty, const GeasValue& v) {
    return conformAt(d, ty, v, 0);
}

Status checkArgs(const GeasContractDesc& d, uint32_t pidx, const GeasValue* frame, size_t nargs) {
    if (!hasTypes(d)) return Status::Ok;
    const GeasItemTypes& it = d.item_types[pidx];
    if (nargs != it.nparams || (nargs > 0 && !frame)) return Status::Type;
    for (size_t i = 0; i < nargs; i++) {
        Status st = conform(d, it.params[i], frame[i]);
        if (st != Status::Ok) return st;
    }
    return Status::Ok;
}

Status checkReturn(const GeasContractDesc& d, uint32_t pidx, const GeasValue& out) {
    if (!hasTypes(d)) return Status::Ok;
    return conform(d, d.item_types[pidx].ret, out);
}

// Unit for no parameter, the value for one, a Tuple of the arguments for
// several, each slot one level below the Tuple
Status checkPayload(const GeasContractDesc& d, uint32_t pidx, const GeasValue& payload) {
    if (!hasTypes(d)) return Status::Ok;
    const GeasItemTypes& it = d.item_types[pidx];
    if (it.nparams == 0) return payload.ty == GEAS_TY_UNIT ? Status::Ok : Status::Type;
    if (it.nparams == 1) return conform(d, it.params[0], payload);
    if (payload.ty != GEAS_TY_TUPLE || payload.as.list.len != it.nparams) return Status::Type;
    if (!payload.as.list.data) return Status::Type;
    const auto* slots = static_cast<const GeasValue*>(payload.as.list.data);
    for (uint32_t i = 0; i < it.nparams; i++) {
        Status st = conformAt(d, it.params[i], slots[i], 1);
        if (st != Status::Ok) return st;
    }
    return Status::Ok;
}

Status checkVow(const GeasContractDesc& d, uint32_t j, const GeasValue& v) {
    if (!hasTypes(d)) return Status::Ok;
    return conform(d, d.vow_types[j], v);
}

Status checkRemedyArg(const GeasContractDesc& d, uint32_t r, const GeasValue& arg) {
    if (!hasTypes(d)) return Status::Ok;
    const GeasItemTypes& it = d.remedy_types[r];
    if (it.nparams == 0) return Status::Ok;
    return conform(d, it.params[0], arg);
}

Status checkRemedyReturn(const GeasContractDesc& d, uint32_t r, const GeasValue& out) {
    if (!hasTypes(d)) return Status::Ok;
    return conform(d, d.remedy_types[r].ret, out);
}

Status checkStoredErr(const GeasContractDesc& d, uint32_t ret, const GeasValue& err) {
    if (valueAbsent(err)) return Status::Ok;
    Outcome o = outcomeTypes(d, ret);
    if (!o.isErrLegal) return Status::Type;
    return conform(d, o.errTy, err);
}

Status checkStoredOk(const GeasContractDesc& d, uint32_t ret, const GeasValue& ok) {
    return conform(d, outcomeTypes(d, ret).okTy, ok);
}

}  // namespace geas::rt
