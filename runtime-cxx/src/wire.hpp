// The canonical wire codec, the park row's own value format. WireWriter
// sizes a value in one pass, which is where every check lives, and writes it
// in a second that cannot fail; WireReader trusts nothing it reads, checks
// every count against the bytes left before allocating, and charges every
// slot it allocates against a budget linear in its input
#pragma once

#include <geas/geas_wire.h>

#include <cstddef>
#include <cstdint>

#include "status.hpp"

namespace geas::rt {

class WireWriter {
public:
    // Validates v and measures it. OOM with the node budget spent leaves
    // isPastNodes set, the case a sizing caller reads as need 0
    Status size(const GeasValue& v, size_t* total);
    bool isPastNodes() const { return nodes_ >= GEAS_VALUE_MAX_NODES; }

    // Writes a value size accepted into buf, which holds its measured size
    static void write(const GeasValue& v, uint8_t* buf);

private:
    Status sizeRec(const GeasValue& v, uint32_t depth);
    Status sizeList(const GeasValue& v, uint32_t depth);
    Status sizeMap(const GeasValue& v, uint32_t depth);
    Status sizeSlots(const GeasValue& v, uint32_t depth);
    Status sizeBoxed(const GeasValue& v, uint32_t depth);
    Status add(uint64_t n);
    static void writeRec(const GeasValue& v, uint8_t** p);

    size_t total_ = 0;
    uint64_t nodes_ = 0;
};

class WireReader {
public:
    WireReader(GeasContract* owner, const uint8_t* buf, size_t len)
        : owner_(owner), p_(buf), left_(len), slots_(len / 8) {}

    Status read(GeasValue& out) { return readRec(out, 1); }
    size_t left() const { return left_; }

private:
    bool take(size_t n, const uint8_t** out);
    bool plausible(uint64_t count) const { return count <= left_ / 8; }
    bool charge(uint64_t count);
    Status readRec(GeasValue& out, uint32_t depth);
    Status readScalar(GeasValue& out, uint32_t ty);
    Status readText(GeasValue& out, uint32_t ty);
    Status readList(GeasValue& out, uint32_t depth);
    Status readTuple(GeasValue& out, uint32_t depth);
    Status readFields(GeasValue& out, uint32_t depth);
    Status readMap(GeasValue& out, uint32_t depth);
    Status readBoxed(GeasValue& out, uint32_t depth);

    GeasContract* owner_;
    const uint8_t* p_;
    size_t left_;
    // The slots the decode may still allocate: every slot holds a value whose
    // 8 byte header no other slot shares
    uint64_t slots_;
};

Status wireFrameWrite(uint32_t kind, uint64_t requestId, uint32_t payloadLen, uint8_t* out);
Status wireFrameRead(const uint8_t* in, GeasWireFrame* out);

}  // namespace geas::rt
