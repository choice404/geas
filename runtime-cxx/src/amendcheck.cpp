// The registrar's check of the amends blocks: every old name present, every
// map entry -1 or inside this version's table with no index taken twice,
// every seed an added item with a known state, and no two blocks for one
// version and hash. The resume through a block is the core's, amend*.cpp
#include <cstdlib>
#include <cstring>

#include "desc.hpp"
#include "owned.hpp"

namespace geas::rt {

namespace {

// n names, nullptr entries allowed only where isNullable says so
bool namesOk(uint32_t n, const char* const* names, bool isNullable) {
    if (n == 0) return true;
    if (!names) return false;
    for (uint32_t i = 0; i < n; i++) {
        if (!names[i] && !isNullable) return false;
    }
    return true;
}

// Every entry -1 or inside a table of nnew, no index twice. taken is scratch
// of nnew bytes, zeroed here
bool mapOk(uint32_t nold, const int32_t* map, uint32_t nnew, uint8_t* taken) {
    if (nold == 0) return true;
    if (!map) return false;
    if (nnew) memset(taken, 0, nnew);
    for (uint32_t i = 0; i < nold; i++) {
        if (map[i] == -1) continue;
        if (map[i] < 0 || static_cast<uint32_t>(map[i]) >= nnew || taken[map[i]]) return false;
        taken[map[i]] = 1;
    }
    return true;
}

// Every seed names an item no old item maps to, once, with a known state.
// taken holds the item map's targets on entry
bool seedsOk(const GeasAmendDesc& a, uint32_t npledges, uint8_t* taken) {
    if (a.nlatches == 0) return true;
    if (!a.latches) return false;
    for (uint32_t l = 0; l < a.nlatches; l++) {
        const GeasAmendLatch& seed = a.latches[l];
        if (seed.item >= npledges || seed.state > GEAS_AMEND_BROKEN) return false;
        if (taken[seed.item]) return false;
        taken[seed.item] = 1;
    }
    return true;
}

bool amendOk(const GeasContractDesc& d, const GeasAmendDesc& a, uint8_t* taken) {
    if (a.from_version == d.version && a.from_shape_hash == d.shape_hash) return false;
    if (!namesOk(a.nold_vows, a.old_vows, false) || !namesOk(a.nold_items, a.old_items, false) ||
        !namesOk(a.nold_subs, a.old_subs, true) ||
        !namesOk(a.nold_remedies, a.old_remedies, false)) {
        return false;
    }
    if (!mapOk(a.nold_vows, a.vow_map, d.nvows, taken)) return false;
    if (!mapOk(a.nold_subs, a.sub_map, d.nsubs, taken)) return false;
    if (!mapOk(a.nold_remedies, a.remedy_map, d.nremedies, taken)) return false;
    // The item map last, its targets stay in taken for the seeds
    if (!mapOk(a.nold_items, a.item_map, d.npledges, taken)) return false;
    if (a.nold_items == 0 && d.npledges) memset(taken, 0, d.npledges);
    return seedsOk(a, d.npledges, taken);
}

uint32_t maxU32(uint32_t a, uint32_t b) {
    return a > b ? a : b;
}

bool isDuplicate(const GeasContractDesc& d, uint32_t i) {
    for (uint32_t j = 0; j < i; j++) {
        if (d.amends[j].from_version == d.amends[i].from_version &&
            d.amends[j].from_shape_hash == d.amends[i].from_shape_hash) {
            return true;
        }
    }
    return false;
}

}  // namespace

Status validateAmends(const GeasContractDesc& d) {
    if (d.namends == 0) return Status::Ok;
    if (!d.amends) return Status::Type;
    uint32_t width = maxU32(maxU32(d.nvows, d.npledges), maxU32(d.nsubs, d.nremedies));
    Owned<uint8_t> taken(width ? static_cast<uint8_t*>(malloc(width)) : nullptr);
    if (width && !taken) return Status::OOM;
    for (uint32_t i = 0; i < d.namends; i++) {
        if (!amendOk(d, d.amends[i], taken.get())) return Status::Type;
        if (isDuplicate(d, i)) return Status::Type;
    }
    return Status::Ok;
}

}  // namespace geas::rt
