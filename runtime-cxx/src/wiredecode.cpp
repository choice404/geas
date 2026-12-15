// The decoder half of the codec. take is the one gate every read goes
// through, so a length can lie all it wants and never reach past the buffer;
// a count the bytes left cannot cover at 8 bytes a value is refused before a
// slot is allocated, and every slot is charged against a budget of len / 8
#include <cstring>

#include "contract.hpp"
#include "values.hpp"
#include "wire.hpp"

namespace geas::rt {

namespace {

uint32_t getU32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t getU64(const uint8_t* p) {
    return static_cast<uint64_t>(getU32(p)) | (static_cast<uint64_t>(getU32(p + 4)) << 32);
}

// A zeroed array of n slots on the owner, nullptr when it cannot be had
GeasValue* slotArray(GeasContract* owner, uint64_t n) {
    auto* data = reinterpret_cast<GeasValue*>(instanceBytes(owner, n * sizeof(GeasValue)));
    if (data) memset(static_cast<void*>(data), 0, static_cast<size_t>(n) * sizeof(GeasValue));
    return data;
}

}  // namespace

bool WireReader::take(size_t n, const uint8_t** out) {
    if (left_ < n) return false;
    *out = p_;
    p_ += n;
    left_ -= n;
    return true;
}

bool WireReader::charge(uint64_t count) {
    if (count > slots_) return false;
    slots_ -= count;
    return true;
}

Status WireReader::readScalar(GeasValue& out, uint32_t ty) {
    const uint8_t* h;
    size_t width = ty == GEAS_TY_CHAR ? 4 : (ty == GEAS_TY_BOOL || ty == GEAS_TY_BYTE ? 1 : 8);
    if (out.tag != 0 || !take(width, &h)) return Status::Type;
    switch (ty) {
    case GEAS_TY_INT:
    case GEAS_TY_UINT:
    case GEAS_TY_FLOAT: {
        uint64_t bits = getU64(h);
        memcpy(&out.as.u, &bits, 8);
        return Status::Ok;
    }
    case GEAS_TY_BOOL:
        if (*h > 1) return Status::Type;
        out.as.b = *h;
        return Status::Ok;
    case GEAS_TY_BYTE:
        out.as.b = *h;
        return Status::Ok;
    default: {
        uint32_t ch = getU32(h);
        // Not a Unicode scalar value
        if (ch > 0x10FFFF || (ch >= 0xD800 && ch <= 0xDFFF)) return Status::Type;
        out.as.ch = ch;
        return Status::Ok;
    }
    }
}

Status WireReader::readText(GeasValue& out, uint32_t ty) {
    const uint8_t* h;
    if (out.tag != 0 || !take(8, &h)) return Status::Type;
    uint64_t len = getU64(h);
    if (len > left_) return Status::Type;
    const uint8_t* bytes;
    take(static_cast<size_t>(len), &bytes);
    if (ty == GEAS_TY_BYTES) return bytesCopyInto(owner_, bytes, len, out);
    out = stringCopy(owner_, bytes, len);
    if (len && !out.as.s.ptr) return Status::OOM;
    return Status::Ok;
}

Status WireReader::readList(GeasValue& out, uint32_t depth) {
    const uint8_t* h;
    if (out.tag != 0 || !take(12, &h)) return Status::Type;
    uint64_t count = getU64(h);
    uint32_t elemTy = getU32(h + 8);
    if (!tagCrosses(elemTy)) return Status::Type;
    if (!plausible(count) || !charge(count)) return Status::Type;
    Status st = listNew(owner_, elemTy, count, out);
    for (uint64_t i = 0; st == Status::Ok && i < count; i++) {
        GeasValue elem;
        if ((st = readRec(elem, depth + 1)) != Status::Ok) return st;
        if (elem.ty != elemTy) return Status::Type;
        st = listPush(owner_, out, elem);
    }
    return st;
}

Status WireReader::readTuple(GeasValue& out, uint32_t depth) {
    const uint8_t* h;
    if (out.tag != 0 || !take(8, &h)) return Status::Type;
    uint64_t arity = getU64(h);
    if (!plausible(arity) || !charge(arity)) return Status::Type;
    Status st = tupleNew(owner_, arity, out);
    auto* slots = static_cast<GeasValue*>(out.as.list.data);
    for (uint64_t i = 0; st == Status::Ok && i < arity; i++) st = readRec(slots[i], depth + 1);
    return st;
}

Status WireReader::readFields(GeasValue& out, uint32_t depth) {
    const uint8_t* h;
    if (out.ty == GEAS_TY_RECORD && out.tag != 0) return Status::Type;
    if (!take(8, &h)) return Status::Type;
    uint64_t count = getU64(h);
    if (!plausible(count) || !charge(count)) return Status::Type;
    GeasValue* fields = nullptr;
    if (count && !(fields = slotArray(owner_, count))) return Status::OOM;
    out.as.list.data = fields;
    out.as.list.len = count;
    out.as.list.cap = count;
    Status st = Status::Ok;
    for (uint64_t i = 0; st == Status::Ok && i < count; i++) st = readRec(fields[i], depth + 1);
    return st;
}

// A map the runtime built has no duplicate keys, so a wire map carrying one
// is malformed, checked once every key is in
Status WireReader::readMap(GeasValue& out, uint32_t depth) {
    const uint8_t* h;
    if (out.tag != 0 || !take(12, &h)) return Status::Type;
    uint64_t slots = getU64(h);
    uint32_t keyTy = getU32(h + 8);
    if (slots % 2 || !tagKeyable(keyTy)) return Status::Type;
    if (!plausible(slots) || !charge(slots)) return Status::Type;
    out = mapNew(keyTy);
    GeasValue* data = nullptr;
    if (slots && !(data = slotArray(owner_, slots))) return Status::OOM;
    out.as.list.data = data;
    out.as.list.len = slots;
    out.as.list.cap = slots;
    for (uint64_t i = 0; i < slots; i++) {
        Status st = readRec(data[i], depth + 1);
        if (st != Status::Ok) return st;
        if (i % 2 == 0 && data[i].ty != keyTy) return Status::Type;
    }
    return mapKeysDistinct(data, slots / 2);
}

// None is eight bytes of header only; Some and both Result arms carry a box
Status WireReader::readBoxed(GeasValue& out, uint32_t depth) {
    if (out.tag > 1) return Status::Type;
    if (out.ty == GEAS_TY_OPTION && out.tag == 0) return Status::Ok;
    if (!charge(1)) return Status::Type;
    GeasValue* box = instanceBox(owner_);
    if (!box) return Status::OOM;
    out.as.box = box;
    return readRec(*box, depth + 1);
}

Status WireReader::readRec(GeasValue& out, uint32_t depth) {
    if (depth > GEAS_WIRE_MAX_DEPTH) return Status::Type;
    const uint8_t* h;
    if (!take(8, &h)) return Status::Type;
    memset(&out, 0, sizeof(out));
    out.ty = getU32(h);
    out.tag = getU32(h + 4);
    switch (out.ty) {
    case GEAS_TY_UNIT: return out.tag == 0 ? Status::Ok : Status::Type;
    case GEAS_TY_INT:
    case GEAS_TY_UINT:
    case GEAS_TY_FLOAT:
    case GEAS_TY_BOOL:
    case GEAS_TY_BYTE:
    case GEAS_TY_CHAR: return readScalar(out, out.ty);
    case GEAS_TY_BYTES:
    case GEAS_TY_STRING: return readText(out, out.ty);
    case GEAS_TY_LIST: return readList(out, depth);
    case GEAS_TY_TUPLE: return readTuple(out, depth);
    case GEAS_TY_RECORD:
    case GEAS_TY_SUM: return readFields(out, depth);
    case GEAS_TY_MAP: return readMap(out, depth);
    case GEAS_TY_OPTION:
    case GEAS_TY_RESULT: return readBoxed(out, depth);
    // An instance handle, a pledge reference, and anything unknown never cross
    default: return Status::Type;
    }
}

}  // namespace geas::rt
