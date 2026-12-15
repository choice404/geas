// Raw byte values and their explicit String and List<Byte> conversions. A
// Bytes value rides the string arm with no terminator and no UTF-8 rule
#include <cstring>

#include "contract.hpp"
#include "values.hpp"

namespace geas::rt {

namespace {

bool validBytes(const GeasValue* value) {
    return value && value->ty == GEAS_TY_BYTES && (value->as.s.len == 0 || value->as.s.ptr);
}

GeasValue bytesValue(uint8_t* ptr, uint64_t len) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_BYTES;
    v.as.s.ptr = ptr;
    v.as.s.len = len;
    return v;
}

}  // namespace

GeasValue bytesCopy(GeasContract* c, const uint8_t* ptr, uint64_t len) {
    if (!c || (!ptr && len) || len > blockMaxBytes) return bytesValue(nullptr, 0);
    GeasValue v = stringCopy(c, ptr, len);
    v.ty = GEAS_TY_BYTES;
    return v;
}

Status bytesCopyInto(GeasContract* c, const uint8_t* ptr, uint64_t len, GeasValue& out) {
    if (!ptr && len) return Status::Type;
    if (len > blockMaxBytes) return Status::OOM;
    out = bytesCopy(c, ptr, len);
    return out.as.s.ptr ? Status::Ok : Status::OOM;
}

Status bytesConcat(GeasContract* c, const GeasValue* a, const GeasValue* b, GeasValue& out) {
    if (!validBytes(a) || !validBytes(b)) return Status::Type;
    if (a->as.s.len > blockMaxBytes || b->as.s.len > blockMaxBytes - a->as.s.len) {
        return Status::OOM;
    }
    GeasValue left = *a;
    GeasValue right = *b;
    left.ty = right.ty = GEAS_TY_STRING;
    Status st = stringConcat(c, left, right, out);
    if (st == Status::Ok) out.ty = GEAS_TY_BYTES;
    return st;
}

// A String copies its bytes; a List<Byte> gathers one byte per element
Status bytesFrom(GeasContract* c, const GeasValue& value, GeasValue& out) {
    if (value.ty == GEAS_TY_STRING) return bytesCopyInto(c, value.as.s.ptr, value.as.s.len, out);
    if (value.ty != GEAS_TY_LIST || value.as.list.elem_ty != GEAS_TY_BYTE) return Status::Type;
    uint64_t count = value.as.list.len;
    const auto* elements = static_cast<const GeasValue*>(value.as.list.data);
    if (count && !elements) return Status::Type;
    if (count > blockMaxBytes) return Status::OOM;
    for (uint64_t i = 0; i < count; i++) {
        if (elements[i].ty != GEAS_TY_BYTE) return Status::Type;
    }
    uint8_t* ptr = instanceBytes(c, count);
    if (!ptr) return Status::OOM;
    for (uint64_t i = 0; i < count; i++) ptr[i] = elements[i].as.b;
    out = bytesValue(ptr, count);
    return Status::Ok;
}

// Some of the text when the bytes are UTF-8, None otherwise
Status bytesText(GeasContract* c, const GeasValue* value, GeasValue& out) {
    if (!validBytes(value)) return Status::Type;
    GeasString bytes = value->as.s;
    memset(&out, 0, sizeof(out));
    out.ty = GEAS_TY_OPTION;
    if (!utf8Valid(bytes.ptr, bytes.len)) return Status::Ok;
    GeasValue* box = instanceBox(c);
    if (!box) return Status::OOM;
    Status st = stringCopyInto(c, bytes.ptr, bytes.len, *box);
    if (st != Status::Ok) return st;
    out.tag = 1;
    out.as.box = box;
    return Status::Ok;
}

Status bytesList(GeasContract* c, const GeasValue* value, GeasValue& out) {
    if (!validBytes(value)) return Status::Type;
    GeasString bytes = value->as.s;
    if (bytes.len > blockMaxBytes / sizeof(GeasValue)) return Status::OOM;
    Status st = listNew(c, GEAS_TY_BYTE, bytes.len, out);
    if (st != Status::Ok) return st;
    auto* elements = static_cast<GeasValue*>(out.as.list.data);
    for (uint64_t i = 0; i < bytes.len; i++) {
        memset(&elements[i], 0, sizeof(elements[i]));
        elements[i].ty = GEAS_TY_BYTE;
        elements[i].as.b = bytes.ptr[i];
    }
    out.as.list.len = bytes.len;
    return Status::Ok;
}

}  // namespace geas::rt
