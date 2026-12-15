// Structural equality and the deep copy, two walks over one shape: what the
// copy can reach, the compare can test. The source of a copy may come
// straight from a host, so nothing it claims is taken on faith: a length with
// no data behind it, a list or a map past its capacity, and nesting past
// copyMaxDepth, a cyclic value among them, are Type; a count past
// valuesMaxCount and a walk past GEAS_VALUE_MAX_NODES nodes are OOM
#include <cstring>

#include "contract.hpp"
#include "values.hpp"

namespace geas::rt {

namespace {

bool eqRec(const GeasValue* a, const GeasValue* b, uint32_t depth);

bool eqText(const GeasValue& a, const GeasValue& b) {
    if (a.as.s.len != b.as.s.len) return false;
    return a.as.s.len == 0 || memcmp(a.as.s.ptr, b.as.s.ptr, a.as.s.len) == 0;
}

bool eqArm(const GeasValue& a, const GeasValue& b, uint32_t depth) {
    if (a.tag != b.tag) return false;
    if (a.as.list.len != b.as.list.len) return false;
    const auto* xa = static_cast<const GeasValue*>(a.as.list.data);
    const auto* xb = static_cast<const GeasValue*>(b.as.list.data);
    if (a.as.list.len && (!xa || !xb)) return xa == xb;
    for (uint64_t i = 0; i < a.as.list.len; i++) {
        if (!eqRec(&xa[i], &xb[i], depth + 1)) return false;
    }
    return true;
}

bool eqBoxed(const GeasValue& a, const GeasValue& b, uint32_t depth) {
    if (a.tag != b.tag) return false;
    if (!a.as.box && !b.as.box) return true;
    if (!a.as.box || !b.as.box) return false;
    return eqRec(static_cast<const GeasValue*>(a.as.box), static_cast<const GeasValue*>(b.as.box),
                 depth + 1);
}

bool eqRec(const GeasValue* a, const GeasValue* b, uint32_t depth) {
    if (!a || !b) return false;
    if (depth >= copyMaxDepth) return false;
    if (a->ty != b->ty) return false;
    switch (a->ty) {
    case GEAS_TY_UNIT: return true;
    case GEAS_TY_INT: return a->as.i == b->as.i;
    case GEAS_TY_UINT: return a->as.u == b->as.u;
    case GEAS_TY_FLOAT: return a->as.f == b->as.f;
    case GEAS_TY_BOOL:
    case GEAS_TY_BYTE: return a->as.b == b->as.b;
    case GEAS_TY_CHAR: return a->as.ch == b->as.ch;
    case GEAS_TY_STRING: return stringEq(*a, *b);
    case GEAS_TY_BYTES: return eqText(*a, *b);
    case GEAS_TY_LIST:
    case GEAS_TY_MAP:
    case GEAS_TY_TUPLE:
    case GEAS_TY_RECORD:
    case GEAS_TY_SUM: return eqArm(*a, *b, depth);
    case GEAS_TY_OPTION:
    case GEAS_TY_RESULT: return eqBoxed(*a, *b, depth);
    // An instance handle is a reference; equality is identity
    case GEAS_TY_INSTANCE: return a->as.box == b->as.box;
    default: return false;
    }
}

class Copier {
public:
    explicit Copier(GeasContract* c) : c_(c) {}
    Status copy(const GeasValue& src, GeasValue& dst, uint32_t depth);

private:
    Status copyArm(const GeasValue& src, GeasValue& dst, uint32_t depth);
    Status copyBoxed(const GeasValue& src, GeasValue& dst, uint32_t depth);

    GeasContract* c_;
    uint64_t nodes_ = 0;
};

// Every element is a node of the copy, so a count past what is left of the
// budget is refused before its array is allocated
Status Copier::copyArm(const GeasValue& src, GeasValue& dst, uint32_t depth) {
    uint64_t n = src.as.list.len;
    const auto* from = static_cast<const GeasValue*>(src.as.list.data);
    if (n && !from) return Status::Type;
    bool isCapped = src.ty == GEAS_TY_LIST || src.ty == GEAS_TY_MAP;
    if (isCapped && n > src.as.list.cap) return Status::Type;
    if (n > valuesMaxCount) return Status::OOM;
    if (n > GEAS_VALUE_MAX_NODES - nodes_) return Status::OOM;
    memset(&dst, 0, sizeof(dst));
    dst.ty = src.ty;
    dst.tag = src.tag;
    dst.as.list.elem_ty = src.as.list.elem_ty;
    dst.as.list.len = n;
    dst.as.list.cap = n;
    if (n == 0) return Status::Ok;
    auto* data = reinterpret_cast<GeasValue*>(instanceBytes(c_, n * sizeof(GeasValue)));
    if (!data) return Status::OOM;
    for (uint64_t i = 0; i < n; i++) {
        Status st = copy(from[i], data[i], depth + 1);
        if (st != Status::Ok) return st;
    }
    dst.as.list.data = data;
    return Status::Ok;
}

// Option follows its box for Some alone, Result for either arm; a tag past
// the arms copies with no payload and is the boundary's to refuse
Status Copier::copyBoxed(const GeasValue& src, GeasValue& dst, uint32_t depth) {
    memset(&dst, 0, sizeof(dst));
    dst.ty = src.ty;
    dst.tag = src.tag;
    bool isFollowed = src.ty == GEAS_TY_OPTION ? src.tag == 1 : src.tag <= 1;
    if (!isFollowed || !src.as.box) return Status::Ok;
    GeasValue* boxed = instanceBox(c_);
    if (!boxed) return Status::OOM;
    Status st = copy(*static_cast<const GeasValue*>(src.as.box), *boxed, depth + 1);
    if (st != Status::Ok) return st;
    dst.as.box = boxed;
    return Status::Ok;
}

Status Copier::copy(const GeasValue& src, GeasValue& dst, uint32_t depth) {
    if (depth >= copyMaxDepth) return Status::Type;
    if (nodes_ >= GEAS_VALUE_MAX_NODES) return Status::OOM;
    nodes_++;
    switch (src.ty) {
    case GEAS_TY_UNIT:
    case GEAS_TY_INT:
    case GEAS_TY_UINT:
    case GEAS_TY_FLOAT:
    case GEAS_TY_BOOL:
    case GEAS_TY_BYTE:
    case GEAS_TY_CHAR:
    case GEAS_TY_PLEDGE_REF:
    // An instance handle is the one reference value: the copy shares it
    case GEAS_TY_INSTANCE:
        dst = src;
        return Status::Ok;
    case GEAS_TY_BYTES: return bytesCopyInto(c_, src.as.s.ptr, src.as.s.len, dst);
    case GEAS_TY_STRING: return stringCopyInto(c_, src.as.s.ptr, src.as.s.len, dst);
    case GEAS_TY_LIST:
    case GEAS_TY_MAP:
    case GEAS_TY_TUPLE:
    case GEAS_TY_RECORD:
    case GEAS_TY_SUM: return copyArm(src, dst, depth);
    case GEAS_TY_OPTION:
    case GEAS_TY_RESULT: return copyBoxed(src, dst, depth);
    default: return Status::Type;
    }
}

}  // namespace

bool valueEq(const GeasValue* a, const GeasValue* b) {
    return eqRec(a, b, 0);
}

// The source and the destination may be one slot, so the copy reads a
// private image of the top value
Status deepCopy(GeasContract* c, const GeasValue& src, GeasValue& dst) {
    GeasValue from = src;
    Copier copier(c);
    return copier.copy(from, dst, 0);
}

}  // namespace geas::rt
