// The course slot types. Every slot starts at the smallest value of its
// type, found through each node's height, the fewest levels any finite value
// of the type nests, settled by relaxation from no finite value downward.
// The registrar refuses a slot type with no finite value, one whose smallest
// value nests past GEAS_VALUE_MAX_DEPTH, and one whose smallest value holds
// past GEAS_SLOT_MIN_NODES_MAX nodes
#include <cstdlib>
#include <cstring>

#include "conform.hpp"
#include "contract.hpp"
#include "desc.hpp"
#include "owned.hpp"
#include "values.hpp"

namespace geas::rt {

namespace {

constexpr uint32_t heightNone = UINT32_MAX;
constexpr uint32_t nodesUnknown = UINT32_MAX;
constexpr uint32_t nodesPast = GEAS_SLOT_MIN_NODES_MAX + 1u;

// The deepest of a run of kids, heightNone when any has no finite value
uint32_t deepest(const uint32_t* heights, const uint32_t* kids, uint32_t n) {
    uint32_t most = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t h = heights[kids[i]];
        if (h == heightNone) return heightNone;
        if (h > most) most = h;
    }
    return most;
}

// The variant of a sum whose fields nest least, the first of equals
uint32_t leastVariant(const uint32_t* heights, const GeasTypeNode& n, uint32_t* height) {
    uint32_t best = 0;
    *height = heightNone;
    for (uint32_t v = 0; v < n.nvariants; v++) {
        uint32_t h = deepest(heights, n.variants[v].fields, n.variants[v].nfields);
        if (h < *height) {
            *height = h;
            best = v;
        }
    }
    return best;
}

// The arm of a Result that nests least, Ok on a tie
uint32_t leastArm(const uint32_t* heights, const GeasTypeNode& n) {
    return heights[n.kids[1]] < heights[n.kids[0]] ? 1 : 0;
}

uint32_t nodeHeight(const uint32_t* heights, const GeasTypeNode& n) {
    uint32_t inner = 0;
    switch (n.tag) {
    case GEAS_TY_TUPLE:
    case GEAS_TY_RECORD: inner = deepest(heights, n.kids, n.nkids); break;
    case GEAS_TY_RESULT: inner = heights[n.kids[leastArm(heights, n)]]; break;
    case GEAS_TY_SUM: leastVariant(heights, n, &inner); break;
    // A scalar, an empty List or Map, and a None stand alone
    default: return 1;
    }
    return inner == heightNone ? heightNone : inner + 1;
}

// Each pass settles at least one more node, so ntypes passes reach the fixed
// point and the pass after it changes nothing
Result<uint32_t*> typeHeights(const GeasContractDesc& d) {
    auto* heights = static_cast<uint32_t*>(malloc(static_cast<size_t>(d.ntypes) * sizeof(uint32_t)));
    if (!heights) return Fail(Status::OOM);
    for (uint32_t i = 0; i < d.ntypes; i++) heights[i] = heightNone;
    bool isChanged = true;
    for (uint32_t pass = 0; isChanged && pass <= d.ntypes; pass++) {
        isChanged = false;
        for (uint32_t i = 0; i < d.ntypes; i++) {
            uint32_t h = nodeHeight(heights, d.types[i]);
            if (h >= heights[i]) continue;
            heights[i] = h;
            isChanged = true;
        }
    }
    return heights;
}

// One more than the sum of a run of counts, saturating at nodesPast
uint32_t nodesOf(const uint32_t* counts, const uint32_t* kids, uint32_t n) {
    uint32_t total = 1;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t k = counts[kids[i]];
        if (k == nodesUnknown) return nodesUnknown;
        total = k >= nodesPast - total ? nodesPast : total + k;
    }
    return total;
}

uint32_t nodeCount(const uint32_t* heights, const uint32_t* counts, const GeasTypeNode& n) {
    switch (n.tag) {
    case GEAS_TY_TUPLE:
    case GEAS_TY_RECORD: return nodesOf(counts, n.kids, n.nkids);
    case GEAS_TY_RESULT: return nodesOf(counts, &n.kids[leastArm(heights, n)], 1);
    case GEAS_TY_SUM: {
        uint32_t height = 0;
        const GeasTypeVariant& v = n.variants[leastVariant(heights, n, &height)];
        return nodesOf(counts, v.fields, v.nfields);
    }
    default: return 1;
    }
}

Result<uint32_t*> typeCounts(const GeasContractDesc& d, const uint32_t* heights) {
    auto* counts = static_cast<uint32_t*>(malloc(static_cast<size_t>(d.ntypes) * sizeof(uint32_t)));
    if (!counts) return Fail(Status::OOM);
    for (uint32_t i = 0; i < d.ntypes; i++) counts[i] = nodesUnknown;
    bool isChanged = true;
    for (uint32_t pass = 0; isChanged && pass <= d.ntypes; pass++) {
        isChanged = false;
        for (uint32_t i = 0; i < d.ntypes; i++) {
            if (counts[i] != nodesUnknown || heights[i] == heightNone) continue;
            counts[i] = nodeCount(heights, counts, d.types[i]);
            if (counts[i] != nodesUnknown) isChanged = true;
        }
    }
    return counts;
}

Status checkSlots(const GeasContractDesc& d, const uint32_t* heights, const uint32_t* counts) {
    for (uint32_t s = 0; s < d.course_nslots; s++) {
        uint32_t ty = d.course_slot_types[s];
        if (ty == GEAS_NO_TYPE) continue;
        if (ty >= d.ntypes || heights[ty] > GEAS_VALUE_MAX_DEPTH) return Status::Type;
        if (counts[ty] > GEAS_SLOT_MIN_NODES_MAX) return Status::Type;
    }
    return Status::Ok;
}

class Zeroer {
public:
    Zeroer(GeasContract* c, const uint32_t* heights) : c_(c), d_(*c->desc), heights_(heights) {}
    Status zero(uint32_t ty, GeasValue& out);

private:
    Status slots(const uint32_t* kids, uint32_t n, GeasValue& out);
    Status result(const GeasTypeNode& n, GeasValue& out);

    GeasContract* c_;
    const GeasContractDesc& d_;
    const uint32_t* heights_;
};

Status Zeroer::slots(const uint32_t* kids, uint32_t n, GeasValue& out) {
    if (n == 0) return Status::Ok;
    auto* data = reinterpret_cast<GeasValue*>(
        instanceBytes(c_, static_cast<uint64_t>(n) * sizeof(GeasValue)));
    if (!data) return Status::OOM;
    out.as.list.data = data;
    out.as.list.len = n;
    out.as.list.cap = n;
    for (uint32_t i = 0; i < n; i++) {
        Status st = zero(kids[i], data[i]);
        if (st != Status::Ok) return st;
    }
    return Status::Ok;
}

// The arm that nests least, its payload boxed unless it is Unit
Status Zeroer::result(const GeasTypeNode& n, GeasValue& out) {
    uint32_t arm = leastArm(heights_, n);
    uint32_t inner = n.kids[arm];
    out.tag = arm;
    if (d_.types[inner].tag == GEAS_TY_UNIT) return Status::Ok;
    auto* box = reinterpret_cast<GeasValue*>(instanceBytes(c_, sizeof(GeasValue)));
    if (!box) return Status::OOM;
    out.as.box = box;
    return zero(inner, *box);
}

// Every choice follows a kid of lower height, so the walk ends within the
// type's height
Status Zeroer::zero(uint32_t ty, GeasValue& out) {
    memset(&out, 0, sizeof(out));
    if (ty == GEAS_NO_TYPE) return Status::Ok;
    const GeasTypeNode& n = d_.types[ty];
    out.ty = n.tag;
    switch (n.tag) {
    case GEAS_TY_LIST:
    case GEAS_TY_MAP:
        out.as.list.elem_ty = d_.types[n.kids[0]].tag;
        return Status::Ok;
    case GEAS_TY_TUPLE:
    case GEAS_TY_RECORD: return slots(n.kids, n.nkids, out);
    case GEAS_TY_SUM: {
        uint32_t height = 0;
        uint32_t v = leastVariant(heights_, n, &height);
        out.tag = v;
        return slots(n.variants[v].fields, n.variants[v].nfields, out);
    }
    case GEAS_TY_RESULT: return result(n, out);
    // Zero is a value of every scalar and the None of an Option
    default: return Status::Ok;
    }
}

}  // namespace

Status validateSlotTypes(const GeasContractDesc& d) {
    if (!d.course_slot_types) return Status::Ok;
    // A slot table rides only a course with slots and a type table to index
    if (!d.course_fn || d.course_nslots == 0 || d.ntypes == 0) return Status::Type;
    Result<uint32_t*> heights = typeHeights(d);
    if (!heights) return heights.error();
    Owned<uint32_t> heightsOwned(*heights);
    Result<uint32_t*> counts = typeCounts(d, *heights);
    if (!counts) return counts.error();
    Owned<uint32_t> countsOwned(*counts);
    return checkSlots(d, *heights, *counts);
}

Status courseSlotsZero(GeasContract* c, GeasValue* slots, uint32_t nslots) {
    const GeasContractDesc& d = *c->desc;
    if (!d.course_slot_types || nslots == 0) return Status::Ok;
    Owned<uint32_t> heights;
    if (d.ntypes > 0) {
        Result<uint32_t*> got = typeHeights(d);
        if (!got) return got.error();
        heights.reset(*got);
    }
    Zeroer zeroer(c, heights.get());
    for (uint32_t s = 0; s < nslots; s++) {
        Status st = zeroer.zero(d.course_slot_types[s], slots[s]);
        if (st != Status::Ok) return st;
    }
    return Status::Ok;
}

uint32_t courseSlotType(const GeasContractDesc& d, uint32_t slot) {
    if (!d.course_slot_types || slot >= d.course_nslots) return GEAS_NO_TYPE;
    return d.course_slot_types[slot];
}

}  // namespace geas::rt
