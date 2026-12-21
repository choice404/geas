// The encoder half of the codec and the frame header. Every check lives in
// the sizing pass, the write pass assumes what it blessed
#include "wire.hpp"

#include <cstring>

#include "values.hpp"

namespace geas::rt {

namespace {

void putU32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v >> 16);
    p[3] = static_cast<uint8_t>(v >> 24);
}

void putU64(uint8_t* p, uint64_t v) {
    putU32(p, static_cast<uint32_t>(v));
    putU32(p + 4, static_cast<uint32_t>(v >> 32));
}

uint32_t getU32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

bool kindKnown(uint32_t kind) {
    return kind >= GEAS_WIRE_HELLO && kind <= GEAS_WIRE_ERROR;
}

}  // namespace

Status wireFrameWrite(uint32_t kind, uint64_t requestId, uint32_t payloadLen, uint8_t* out) {
    if (!kindKnown(kind)) return Status::Type;
    if (payloadLen > GEAS_WIRE_MAX_PAYLOAD) return Status::OOM;
    memcpy(out, GEAS_WIRE_MAGIC, 4);
    putU32(out + 4, kind);
    putU64(out + 8, requestId);
    putU32(out + 16, payloadLen);
    return Status::Ok;
}

Status wireFrameRead(const uint8_t* in, GeasWireFrame* out) {
    if (memcmp(in, GEAS_WIRE_MAGIC, 4) != 0) return Status::Type;
    uint32_t kind = getU32(in + 4);
    if (!kindKnown(kind)) return Status::Type;
    uint32_t payloadLen = getU32(in + 16);
    if (payloadLen > GEAS_WIRE_MAX_PAYLOAD) return Status::OOM;
    out->kind = kind;
    out->request_id = static_cast<uint64_t>(getU32(in + 8)) |
                      (static_cast<uint64_t>(getU32(in + 12)) << 32);
    out->payload_len = payloadLen;
    return Status::Ok;
}

Status WireWriter::add(uint64_t n) {
    if (n > SIZE_MAX - total_) return Status::OOM;
    total_ += static_cast<size_t>(n);
    return Status::Ok;
}

Status WireWriter::size(const GeasValue& v, size_t* total) {
    Status st = sizeRec(v, 1);
    *total = total_;
    return st;
}

Status WireWriter::sizeList(const GeasValue& v, uint32_t depth) {
    if (v.tag != 0) return Status::Type;
    if (!tagCrosses(v.as.list.elem_ty)) return Status::Type;
    if (v.as.list.len && !v.as.list.data) return Status::Type;
    if (v.as.list.len > v.as.list.cap) return Status::Type;
    Status st = add(12);
    const auto* e = static_cast<const GeasValue*>(v.as.list.data);
    for (uint64_t i = 0; st == Status::Ok && i < v.as.list.len; i++) {
        if (e[i].ty != v.as.list.elem_ty) return Status::Type;
        st = sizeRec(e[i], depth + 1);
    }
    return st;
}

// The decoder refuses a map with a key twice, so the encoder never writes one
Status WireWriter::sizeMap(const GeasValue& v, uint32_t depth) {
    if (v.tag != 0) return Status::Type;
    if (!tagKeyable(v.as.list.elem_ty)) return Status::Type;
    if (v.as.list.len % 2) return Status::Type;
    if (v.as.list.len && !v.as.list.data) return Status::Type;
    if (v.as.list.len > v.as.list.cap) return Status::Type;
    Status st = add(12);
    const auto* e = static_cast<const GeasValue*>(v.as.list.data);
    for (uint64_t i = 0; st == Status::Ok && i < v.as.list.len; i++) {
        if (i % 2 == 0 && e[i].ty != v.as.list.elem_ty) return Status::Type;
        st = sizeRec(e[i], depth + 1);
    }
    if (st != Status::Ok) return st;
    return mapKeysDistinct(e, v.as.list.len / 2);
}

// A fixed arity holds data behind any length; its capacity is never read
Status WireWriter::sizeSlots(const GeasValue& v, uint32_t depth) {
    if (v.ty != GEAS_TY_SUM && v.tag != 0) return Status::Type;
    if (v.as.list.len && !v.as.list.data) return Status::Type;
    Status st = add(8);
    const auto* e = static_cast<const GeasValue*>(v.as.list.data);
    for (uint64_t i = 0; st == Status::Ok && i < v.as.list.len; i++) st = sizeRec(e[i], depth + 1);
    return st;
}

// A Result arm with no box is the Ok or Err of Unit, written as the boxed
// Unit it stands for, one header
Status WireWriter::sizeBoxed(const GeasValue& v, uint32_t depth) {
    if (v.tag > 1) return Status::Type;
    const auto* box = static_cast<const GeasValue*>(v.as.box);
    if (v.ty == GEAS_TY_OPTION) {
        if (v.tag == 0) return box ? Status::Type : Status::Ok;
        if (!box) return Status::Type;
        return sizeRec(*box, depth + 1);
    }
    if (box) return sizeRec(*box, depth + 1);
    if (depth + 1 > GEAS_WIRE_MAX_DEPTH) return Status::Type;
    return add(8);
}

Status WireWriter::sizeRec(const GeasValue& v, uint32_t depth) {
    if (depth > GEAS_WIRE_MAX_DEPTH) return Status::Type;
    if (nodes_ >= GEAS_VALUE_MAX_NODES) return Status::OOM;
    nodes_++;
    Status st = add(8);
    if (st != Status::Ok) return st;
    switch (v.ty) {
    case GEAS_TY_UNIT: return v.tag == 0 ? Status::Ok : Status::Type;
    case GEAS_TY_INT:
    case GEAS_TY_UINT:
    case GEAS_TY_FLOAT: return v.tag == 0 ? add(8) : Status::Type;
    case GEAS_TY_BOOL: return (v.tag != 0 || v.as.b > 1) ? Status::Type : add(1);
    case GEAS_TY_BYTE: return v.tag == 0 ? add(1) : Status::Type;
    case GEAS_TY_CHAR:
        if (v.tag != 0 || v.as.ch > 0x10FFFF || (v.as.ch >= 0xD800 && v.as.ch <= 0xDFFF))
            return Status::Type;
        return add(4);
    case GEAS_TY_BYTES:
    case GEAS_TY_STRING:
        if (v.tag != 0 || (v.as.s.len && !v.as.s.ptr)) return Status::Type;
        if ((st = add(8)) != Status::Ok) return st;
        return add(v.as.s.len);
    case GEAS_TY_LIST: return sizeList(v, depth);
    case GEAS_TY_MAP: return sizeMap(v, depth);
    case GEAS_TY_TUPLE:
    case GEAS_TY_RECORD:
    case GEAS_TY_SUM: return sizeSlots(v, depth);
    case GEAS_TY_OPTION:
    case GEAS_TY_RESULT: return sizeBoxed(v, depth);
    // An instance handle, a pledge reference, and anything unknown
    default: return Status::Type;
    }
}

void WireWriter::write(const GeasValue& v, uint8_t* buf) {
    uint8_t* p = buf;
    writeRec(v, &p);
}

void WireWriter::writeRec(const GeasValue& v, uint8_t** p) {
    putU32(*p, v.ty);
    putU32(*p + 4, v.tag);
    *p += 8;
    const auto* e = static_cast<const GeasValue*>(v.as.list.data);
    switch (v.ty) {
    case GEAS_TY_INT:
    case GEAS_TY_UINT:
    case GEAS_TY_FLOAT: {
        uint64_t bits;
        memcpy(&bits, &v.as.u, 8);
        putU64(*p, bits);
        *p += 8;
        return;
    }
    case GEAS_TY_BOOL:
    case GEAS_TY_BYTE: *(*p)++ = v.as.b; return;
    case GEAS_TY_CHAR:
        putU32(*p, v.as.ch);
        *p += 4;
        return;
    case GEAS_TY_BYTES:
    case GEAS_TY_STRING:
        putU64(*p, v.as.s.len);
        *p += 8;
        if (v.as.s.len) memcpy(*p, v.as.s.ptr, static_cast<size_t>(v.as.s.len));
        *p += v.as.s.len;
        return;
    case GEAS_TY_LIST:
    case GEAS_TY_MAP:
        putU64(*p, v.as.list.len);
        putU32(*p + 8, v.as.list.elem_ty);
        *p += 12;
        for (uint64_t i = 0; i < v.as.list.len; i++) writeRec(e[i], p);
        return;
    case GEAS_TY_TUPLE:
    case GEAS_TY_RECORD:
    case GEAS_TY_SUM:
        putU64(*p, v.as.list.len);
        *p += 8;
        for (uint64_t i = 0; i < v.as.list.len; i++) writeRec(e[i], p);
        return;
    case GEAS_TY_OPTION:
        if (v.tag == 1) writeRec(*static_cast<const GeasValue*>(v.as.box), p);
        return;
    case GEAS_TY_RESULT:
        if (v.as.box) return writeRec(*static_cast<const GeasValue*>(v.as.box), p);
        putU32(*p, GEAS_TY_UNIT);
        putU32(*p + 4, 0);
        *p += 8;
        return;
    // Unit carries its header alone
    default: return;
    }
}

}  // namespace geas::rt
