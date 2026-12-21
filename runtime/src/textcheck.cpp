// The structural facts the wire codec and the checked boundary share: which
// tags cross, which are keyable, strict UTF-8, and distinct map keys
#include <cstdlib>
#include <cstring>

#include "owned.hpp"
#include "values.hpp"

namespace geas::rt {

namespace {

// A map with this many pairs or fewer compares every pair of keys, which
// beats a sort at that size
constexpr uint64_t mapScanPairs = 16;

constexpr uint32_t unicodeMax = 0x10FFFF;

template <class T>
int threeWay(T a, T b) {
    return a < b ? -1 : (a > b ? 1 : 0);
}

// Orders two keys of one keyable tag the way valueEq tells them apart, by
// value for the scalars and by bytes then length for a String
int keyCmp(const void* pa, const void* pb) {
    const GeasValue* a = *static_cast<const GeasValue* const*>(pa);
    const GeasValue* b = *static_cast<const GeasValue* const*>(pb);
    if (a->ty != b->ty) return a->ty < b->ty ? -1 : 1;
    switch (a->ty) {
    case GEAS_TY_INT: return threeWay(a->as.i, b->as.i);
    case GEAS_TY_BOOL:
    case GEAS_TY_BYTE: return threeWay(a->as.b, b->as.b);
    case GEAS_TY_CHAR: return threeWay(a->as.ch, b->as.ch);
    case GEAS_TY_STRING: {
        uint64_t n = a->as.s.len < b->as.s.len ? a->as.s.len : b->as.s.len;
        int byBytes = n ? memcmp(a->as.s.ptr, b->as.s.ptr, n) : 0;
        if (byBytes != 0) return byBytes;
        return threeWay(a->as.s.len, b->as.s.len);
    }
    default: return threeWay(a->as.u, b->as.u);
    }
}

// One scalar's lead byte: its payload bits, the least scalar its length may
// spell, and the continuation bytes it wants. false for a byte no sequence
// starts with
bool leadByte(uint8_t first, uint32_t* scalar, uint32_t* minimum, unsigned* following) {
    if (first >= 0xc2 && first <= 0xdf) {
        *scalar = first & 0x1f;
        *minimum = 0x80;
        *following = 1;
    } else if (first >= 0xe0 && first <= 0xef) {
        *scalar = first & 0x0f;
        *minimum = 0x800;
        *following = 2;
    } else if (first >= 0xf0 && first <= 0xf4) {
        *scalar = first & 0x07;
        *minimum = 0x10000;
        *following = 3;
    } else {
        return false;
    }
    return true;
}

}  // namespace

bool tagCrosses(uint32_t ty) {
    return (ty <= GEAS_TY_SUM && ty != GEAS_TY_PLEDGE_REF) || ty == GEAS_TY_BYTES;
}

bool tagKeyable(uint32_t ty) {
    switch (ty) {
    case GEAS_TY_INT:
    case GEAS_TY_UINT:
    case GEAS_TY_BOOL:
    case GEAS_TY_BYTE:
    case GEAS_TY_CHAR:
    case GEAS_TY_STRING: return true;
    default: return false;
    }
}

bool utf8Valid(const uint8_t* ptr, uint64_t len) {
    uint64_t offset = 0;
    while (offset < len) {
        uint8_t first = ptr[offset++];
        if (first < 0x80) continue;
        uint32_t scalar, minimum;
        unsigned following;
        if (!leadByte(first, &scalar, &minimum, &following)) return false;
        if (len - offset < following) return false;
        for (unsigned i = 0; i < following; i++) {
            uint8_t next = ptr[offset++];
            if ((next & 0xc0) != 0x80) return false;
            scalar = (scalar << 6) | (next & 0x3f);
        }
        if (scalar < minimum || scalar > unicodeMax) return false;
        if (scalar >= 0xd800 && scalar <= 0xdfff) return false;
    }
    return true;
}

// Small maps compare every pair of keys; larger ones sort pointers to the
// keys and compare neighbours, n log n time and n pointers of scratch
Status mapKeysDistinct(const GeasValue* data, uint64_t npairs) {
    if (npairs < 2) return Status::Ok;
    if (npairs <= mapScanPairs) {
        for (uint64_t i = 1; i < npairs; i++) {
            for (uint64_t j = 0; j < i; j++) {
                if (valueEq(&data[2 * i], &data[2 * j])) return Status::Type;
            }
        }
        return Status::Ok;
    }
    if (npairs > SIZE_MAX / sizeof(const GeasValue*)) return Status::OOM;
    Owned<const GeasValue*> keys(
        static_cast<const GeasValue**>(malloc(static_cast<size_t>(npairs) * sizeof(const GeasValue*))));
    if (!keys) return Status::OOM;
    for (uint64_t i = 0; i < npairs; i++) keys[i] = &data[2 * i];
    qsort(keys.get(), static_cast<size_t>(npairs), sizeof(const GeasValue*), keyCmp);
    for (uint64_t i = 1; i < npairs; i++) {
        if (keyCmp(&keys[i - 1], &keys[i]) == 0) return Status::Type;
    }
    return Status::Ok;
}

}  // namespace geas::rt
