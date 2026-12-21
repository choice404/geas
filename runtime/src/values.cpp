// The builders: every allocation a value needs lands on its instance heap
// under the instance lock, which is recursive, so a builder is as safe from
// a body that already holds it as from a host thread that does not. Two
// threads mutating one GeasValue remain a host bug
#include "values.hpp"

#include <cstring>

#include "contract.hpp"

namespace geas::rt {

namespace {

GeasValue zeroValue(uint32_t ty) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = ty;
    return v;
}

// A zeroed array of n values on the heap; n is within valuesMaxCount
GeasValue* valueArray(GeasContract* c, uint64_t n) {
    auto* data = reinterpret_cast<GeasValue*>(instanceBytes(c, n * sizeof(GeasValue)));
    if (data) memset(static_cast<void*>(data), 0, static_cast<size_t>(n) * sizeof(GeasValue));
    return data;
}

// The slot of k's value inside m, -1 for a miss
int64_t mapFind(const GeasValue& m, const GeasValue& k) {
    const auto* e = static_cast<const GeasValue*>(m.as.list.data);
    for (uint64_t i = 0; i + 1 < m.as.list.len; i += 2) {
        if (valueEq(&e[i], &k)) return static_cast<int64_t>(i + 1);
    }
    return -1;
}

// Moves the arm's live slots into a fresh array of cap slots
Status armGrow(GeasContract* c, GeasValue& arm, uint64_t cap) {
    auto* data = reinterpret_cast<GeasValue*>(instanceBytes(c, cap * sizeof(GeasValue)));
    if (!data) return Status::OOM;
    if (arm.as.list.len) memcpy(data, arm.as.list.data, arm.as.list.len * sizeof(GeasValue));
    arm.as.list.data = data;
    arm.as.list.cap = cap;
    return Status::Ok;
}

}  // namespace

uint8_t* instanceBytes(GeasContract* c, uint64_t n) {
    if (n > blockMaxBytes) return nullptr;
    InstanceGuard guard(c);
    return c->heap.take(n);
}

GeasValue* instanceBox(GeasContract* c) {
    auto* v = reinterpret_cast<GeasValue*>(instanceBytes(c, sizeof(GeasValue)));
    if (v) *v = zeroValue(GEAS_TY_UNIT);
    return v;
}

GeasValue stringCopy(GeasContract* c, const uint8_t* utf8, uint64_t len) {
    GeasValue v = zeroValue(GEAS_TY_STRING);
    if (!utf8 && len) return v;
    if (!c) return v;
    uint8_t* dst = instanceBytes(c, len);
    if (dst && len) memcpy(dst, utf8, len);
    v.as.s.ptr = dst;
    v.as.s.len = dst ? len : 0;
    return v;
}

Status stringCopyInto(GeasContract* c, const uint8_t* utf8, uint64_t len, GeasValue& out) {
    if (!utf8 && len) return Status::Type;
    if (len > blockMaxBytes) return Status::OOM;
    out = stringCopy(c, utf8, len);
    return out.as.s.ptr ? Status::Ok : Status::OOM;
}

Status stringConcat(GeasContract* c, const GeasValue& a, const GeasValue& b, GeasValue& out) {
    if (a.ty != GEAS_TY_STRING || b.ty != GEAS_TY_STRING) return Status::Type;
    uint64_t n = a.as.s.len + b.as.s.len;
    uint8_t* buf = instanceBytes(c, n);
    if (!buf) return Status::OOM;
    if (a.as.s.len) memcpy(buf, a.as.s.ptr, a.as.s.len);
    if (b.as.s.len) memcpy(buf + a.as.s.len, b.as.s.ptr, b.as.s.len);
    out = zeroValue(GEAS_TY_STRING);
    out.as.s.ptr = buf;
    out.as.s.len = n;
    return Status::Ok;
}

bool stringEq(const GeasValue& a, const GeasValue& b) {
    if (a.ty != GEAS_TY_STRING || b.ty != GEAS_TY_STRING) return false;
    if (a.as.s.len != b.as.s.len) return false;
    if (a.as.s.len == 0) return true;
    return memcmp(a.as.s.ptr, b.as.s.ptr, a.as.s.len) == 0;
}

Status listNew(GeasContract* c, uint32_t elemTy, uint64_t cap, GeasValue& out) {
    out = zeroValue(GEAS_TY_LIST);
    out.as.list.elem_ty = elemTy;
    if (cap == 0) return Status::Ok;
    if (cap > valuesMaxCount) return Status::OOM;
    GeasValue* data = valueArray(c, cap);
    if (!data) return Status::OOM;
    out.as.list.data = data;
    out.as.list.cap = cap;
    return Status::Ok;
}

// The list is a node of its own, so it holds at most one fewer elements than
// the node budget every boundary holds
Status listPush(GeasContract* c, GeasValue& list, const GeasValue& elem) {
    if (list.ty != GEAS_TY_LIST) return Status::Type;
    if (elem.ty != list.as.list.elem_ty) return Status::Type;
    if (list.as.list.len > list.as.list.cap) return Status::Type;
    if (list.as.list.len && !list.as.list.data) return Status::Type;
    if (list.as.list.len >= GEAS_VALUE_MAX_NODES - 1) return Status::OOM;
    if (list.as.list.len == list.as.list.cap) {
        if (list.as.list.cap > valuesMaxCount / 2) return Status::OOM;
        Status st = armGrow(c, list, list.as.list.cap ? list.as.list.cap * 2 : 4);
        if (st != Status::Ok) return st;
    }
    static_cast<GeasValue*>(list.as.list.data)[list.as.list.len++] = elem;
    return Status::Ok;
}

const GeasValue* listGet(const GeasValue& v, uint64_t idx) {
    if (v.ty != GEAS_TY_LIST && v.ty != GEAS_TY_TUPLE) return nullptr;
    if (idx >= v.as.list.len) return nullptr;
    return static_cast<const GeasValue*>(v.as.list.data) + idx;
}

Status listSet(GeasValue& list, uint64_t idx, const GeasValue& elem) {
    if (list.ty != GEAS_TY_LIST) return Status::Type;
    if (elem.ty != list.as.list.elem_ty) return Status::Type;
    if (idx >= list.as.list.len) return Status::Type;
    static_cast<GeasValue*>(list.as.list.data)[idx] = elem;
    return Status::Ok;
}

GeasValue mapNew(uint32_t keyTy) {
    GeasValue v = zeroValue(GEAS_TY_MAP);
    v.as.list.elem_ty = keyTy;
    return v;
}

// Both halves are deep copied before anything is committed, so an OOM mid
// copy leaves the map as it was. A new pair adds two nodes, and the map is a
// node of its own
Status mapSet(GeasContract* c, GeasValue& m, const GeasValue& k, const GeasValue& v) {
    if (m.ty != GEAS_TY_MAP) return Status::Type;
    if (k.ty != m.as.list.elem_ty) return Status::Type;
    if (m.as.list.len % 2 || m.as.list.len > m.as.list.cap) return Status::Type;
    if (m.as.list.len && !m.as.list.data) return Status::Type;
    GeasValue vc;
    Status st = deepCopy(c, v, vc);
    if (st != Status::Ok) return st;
    int64_t hit = mapFind(m, k);
    if (hit >= 0) {
        static_cast<GeasValue*>(m.as.list.data)[hit] = vc;
        return Status::Ok;
    }
    if (m.as.list.len + 2 > GEAS_VALUE_MAX_NODES - 1) return Status::OOM;
    GeasValue kc;
    st = deepCopy(c, k, kc);
    if (st != Status::Ok) return st;
    if (m.as.list.len + 2 > m.as.list.cap) {
        if (m.as.list.cap > valuesMaxCount / 2) return Status::OOM;
        st = armGrow(c, m, m.as.list.cap ? m.as.list.cap * 2 : 8);
        if (st != Status::Ok) return st;
    }
    auto* e = static_cast<GeasValue*>(m.as.list.data);
    e[m.as.list.len] = kc;
    e[m.as.list.len + 1] = vc;
    m.as.list.len += 2;
    return Status::Ok;
}

bool mapGet(const GeasValue& m, const GeasValue& k, const GeasValue** out) {
    if (m.ty != GEAS_TY_MAP) return false;
    if (k.ty != m.as.list.elem_ty) return false;
    int64_t hit = mapFind(m, k);
    if (hit < 0) return false;
    *out = static_cast<const GeasValue*>(m.as.list.data) + hit;
    return true;
}

Status tupleNew(GeasContract* c, uint64_t count, GeasValue& out) {
    out = zeroValue(GEAS_TY_TUPLE);
    if (count == 0) return Status::Ok;
    if (count > valuesMaxCount) return Status::OOM;
    GeasValue* data = valueArray(c, count);
    if (!data) return Status::OOM;
    out.as.list.data = data;
    out.as.list.len = count;
    out.as.list.cap = count;
    return Status::Ok;
}

}  // namespace geas::rt
