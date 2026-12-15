// The frame a body sees and the by reference protocol around it. A ref
// copies a scalar, a String, or Bytes in at fulfillment entry and writes it
// back at delivery: in place under the instance lock when it has no
// callback, through its callback afterwards when it has one
#include <cstdlib>
#include <cstring>

#include "conform.hpp"
#include "contract.hpp"
#include "events.hpp"
#include "fulfill.hpp"
#include "values.hpp"

namespace geas::rt {

namespace {

bool isBytesTag(uint32_t ty) {
    return ty == GEAS_TY_STRING || ty == GEAS_TY_BYTES;
}

Status refCopyIn(GeasContract* c, const GeasRef& r, GeasValue& slot) {
    if (!r.host_ptr) return Status::Type;
    memset(static_cast<void*>(&slot), 0, sizeof(slot));
    slot.ty = r.ty;
    const void* p = r.host_ptr;
    switch (static_cast<GeasTypeTag>(r.ty)) {
    case GEAS_TY_INT: slot.as.i = *static_cast<const int64_t*>(p); return Status::Ok;
    case GEAS_TY_UINT: slot.as.u = *static_cast<const uint64_t*>(p); return Status::Ok;
    case GEAS_TY_FLOAT: slot.as.f = *static_cast<const double*>(p); return Status::Ok;
    case GEAS_TY_BOOL:
    case GEAS_TY_BYTE: slot.as.b = *static_cast<const uint8_t*>(p); return Status::Ok;
    case GEAS_TY_CHAR: slot.as.ch = *static_cast<const uint32_t*>(p); return Status::Ok;
    case GEAS_TY_BYTES: {
        const auto* s = static_cast<const GeasString*>(p);
        return bytesCopyInto(c, s->ptr, s->len, slot);
    }
    case GEAS_TY_STRING: {
        const auto* s = static_cast<const GeasString*>(p);
        return stringCopyInto(c, s->ptr, s->len, slot);
    }
    default:
        return Status::Type;
    }
}

Status refWriteDefault(const GeasRef& r, const GeasValue& slot) {
    void* p = r.host_ptr;
    switch (static_cast<GeasTypeTag>(r.ty)) {
    case GEAS_TY_INT: *static_cast<int64_t*>(p) = slot.as.i; return Status::Ok;
    case GEAS_TY_UINT: *static_cast<uint64_t*>(p) = slot.as.u; return Status::Ok;
    case GEAS_TY_FLOAT: *static_cast<double*>(p) = slot.as.f; return Status::Ok;
    case GEAS_TY_BOOL:
    case GEAS_TY_BYTE: *static_cast<uint8_t*>(p) = slot.as.b; return Status::Ok;
    case GEAS_TY_CHAR: *static_cast<uint32_t*>(p) = slot.as.ch; return Status::Ok;
    case GEAS_TY_BYTES:
    case GEAS_TY_STRING: *static_cast<GeasString*>(p) = slot.as.s; return Status::Ok;
    default: return Status::Type;
    }
}

// The value arguments deep copied first, the refs copied in behind them
Status buildFrame(GeasContract* c, const GeasValue* args, size_t nargs, const GeasRef* refs,
                  size_t nrefs, GeasValue** out) {
    *out = nullptr;
    if (nrefs > SIZE_MAX - nargs) return Status::OOM;
    size_t total = nargs + nrefs;
    if (total == 0) return Status::Ok;
    if (total > SIZE_MAX / sizeof(GeasValue)) return Status::OOM;
    auto* frame = reinterpret_cast<GeasValue*>(instanceBytes(c, total * sizeof(GeasValue)));
    if (!frame) return Status::OOM;
    memset(static_cast<void*>(frame), 0, total * sizeof(GeasValue));
    for (size_t i = 0; i < nargs; i++) {
        Status st = deepCopy(c, args[i], frame[i]);
        if (st != Status::Ok) return st;
    }
    for (size_t i = 0; i < nrefs; i++) {
        Status st = refCopyIn(c, refs[i], frame[nargs + i]);
        if (st != Status::Ok) return st;
    }
    *out = frame;
    return Status::Ok;
}

// Sizes the block for the callbacks among the refs, OOM on overflow
Status writeBackAlloc(const GeasRef* refs, const GeasValue* slots, size_t nrefs,
                      WriteBackSet& set) {
    size_t ncalls = 0;
    size_t nbytes = 0;
    for (size_t i = 0; i < nrefs; i++) {
        if (!refs[i].write_back) continue;
        ncalls++;
        if (!isBytesTag(slots[i].ty)) continue;
        if (slots[i].as.s.len > SIZE_MAX - nbytes) return Status::OOM;
        nbytes += static_cast<size_t>(slots[i].as.s.len);
    }
    if (ncalls == 0) return Status::Ok;
    if (ncalls > (SIZE_MAX - nbytes) / sizeof(WriteBackCall)) return Status::OOM;
    set.calls = static_cast<WriteBackCall*>(malloc(ncalls * sizeof(WriteBackCall) + nbytes));
    if (!set.calls) return Status::OOM;
    set.ncalls = ncalls;
    return Status::Ok;
}

void writeBackDrop(WriteBackSet& set) {
    free(set.calls);
    set = WriteBackSet{nullptr, 0};
}

}  // namespace

Status prepareFrame(GeasContract* c, uint32_t pidx, const GeasValue* args, size_t nargs,
                    const GeasRef* refs, size_t nrefs, GeasValue** out) {
    HeapBlock* mark = c->heap.mark();
    Status st = buildFrame(c, args, nargs, refs, nrefs, out);
    if (st == Status::Ok) st = checkArgs(*c->desc, pidx, *out, nargs + nrefs);
    if (st == Status::Ok) return st;
    *out = nullptr;
    c->heap.release(mark);
    return st;
}

Status writeBackTake(GeasContract* c, const GeasRef* refs, const GeasValue* slots, size_t nrefs,
                     WriteBackSet& set) {
    set = WriteBackSet{nullptr, 0};
    for (size_t i = 0; i < nrefs; i++) {
        if (slots[i].ty != refs[i].ty) return Status::Type;
    }
    Status st = writeBackAlloc(refs, slots, nrefs, set);
    if (st != Status::Ok) return st;
    auto* bytes = reinterpret_cast<uint8_t*>(set.calls + set.ncalls);
    size_t n = 0;
    for (size_t i = 0; i < nrefs; i++) {
        if (!refs[i].write_back) {
            st = refWriteDefault(refs[i], slots[i]);
            if (st == Status::Ok) continue;
            writeBackDrop(set);
            return st;
        }
        WriteBackCall& call = set.calls[n++];
        call = WriteBackCall{refs[i], slots[i]};
        if (!isBytesTag(slots[i].ty) || slots[i].as.s.len == 0) continue;
        memcpy(bytes, slots[i].as.s.ptr, static_cast<size_t>(slots[i].as.s.len));
        call.value.as.s.ptr = bytes;
        bytes += slots[i].as.s.len;
    }
    if (set.ncalls) c->writeBacks++;
    return Status::Ok;
}

// Then the lock again to end the count that kept geas_contract_free away,
// the last touch of the instance
void writeBackRun(GeasContract* c, WriteBackSet& set) {
    if (!set.ncalls) return;
    enterWriteBack();
    for (size_t i = 0; i < set.ncalls; i++) {
        const WriteBackCall& call = set.calls[i];
        call.ref.write_back(call.ref.host_ptr, &call.value, call.ref.user);
    }
    leaveWriteBack();
    writeBackDrop(set);
    InstanceGuard guard(c);
    c->writeBacks--;
}

}  // namespace geas::rt
