#include "iname.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace geas::rt {

namespace {

// The contract level mangled name, the pledge format with an empty symbol
// slot of length 0 and the shape hash where a pledge carries its signature
// hash: __geas_ash_{len}{contract}_0_{shapehash16}_v{ver}
char* contractMangled(const GeasContractDesc& d) {
    size_t len = strlen(d.name);
    auto hash = static_cast<unsigned long long>(d.shape_hash);
    int n = snprintf(nullptr, 0, "__geas_ash_%zu%s_0_%016llx_v%u", len, d.name, hash, d.version);
    if (n < 0) return nullptr;
    auto* s = static_cast<char*>(malloc(static_cast<size_t>(n) + 1));
    if (!s) return nullptr;
    snprintf(s, static_cast<size_t>(n) + 1, "__geas_ash_%zu%s_0_%016llx_v%u", len, d.name, hash,
             d.version);
    return s;
}

// One canonical line, the format docs/abi.md pins
int entryLine(const GeasInameEntry& e, char* buf, size_t cap) {
    return snprintf(buf, cap, "%s %s %016llx v%u\n", e.mangled,
                    e.kind == GEAS_INAME_CONTRACT ? "contract" : "pledge",
                    static_cast<unsigned long long>(e.shape_hash), e.version);
}

GeasInameEntry contractEntry(const GeasContractDesc& d, const char* mangled) {
    GeasInameEntry e;
    memset(&e, 0, sizeof(e));
    e.mangled = mangled;
    e.kind = GEAS_INAME_CONTRACT;
    e.contract = d.name;
    e.shape_hash = d.shape_hash;
    e.version = d.version;
    return e;
}

GeasInameEntry pledgeEntry(const GeasContractDesc& d, const GeasPledgeDesc& p) {
    GeasInameEntry e = contractEntry(d, p.mangled);
    e.kind = GEAS_INAME_PLEDGE;
    e.symbol = p.name;
    e.nargs = p.nargs;
    return e;
}

}  // namespace

bool InameTable::find(const char* mangled, size_t* pos) const {
    size_t lo = 0;
    size_t hi = rows_.size();
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int cmp = strcmp(rows_[mid].mangled, mangled);
        if (cmp == 0) {
            *pos = mid;
            return true;
        }
        if (cmp < 0) lo = mid + 1;
        else hi = mid;
    }
    *pos = lo;
    return false;
}

Status InameTable::insert(const GeasInameEntry& e) {
    size_t pos;
    if (find(e.mangled, &pos)) return Status::Name;
    return rows_.insert(pos, e);
}

void InameTable::removeContract(const char* contract) {
    size_t w = 0;
    for (size_t r = 0; r < rows_.size(); r++) {
        GeasInameEntry e = rows_[r];
        if (strcmp(e.contract, contract) == 0) {
            if (e.kind == GEAS_INAME_CONTRACT) free(const_cast<char*>(e.mangled));
            continue;
        }
        rows_[w++] = e;
    }
    rows_.truncate(w);
}

Status InameTable::registerContract(const GeasContractDesc& d) {
    char* mangled = contractMangled(d);
    if (!mangled) return Status::OOM;
    Status st = insert(contractEntry(d, mangled));
    if (st != Status::Ok) {
        free(mangled);
        return st;
    }
    for (uint32_t i = 0; i < d.npledges; i++) {
        if (!d.pledges[i].mangled) continue;
        st = insert(pledgeEntry(d, d.pledges[i]));
        if (st == Status::Ok) continue;
        removeContract(d.name);
        return st;
    }
    return Status::Ok;
}

Status InameTable::lookup(const char* mangled, GeasInameEntry* out) const {
    size_t pos;
    if (!find(mangled, &pos)) return Status::Name;
    *out = rows_[pos];
    return Status::Ok;
}

Status InameTable::at(size_t i, GeasInameEntry* out) const {
    if (i >= rows_.size()) return Status::Name;
    *out = rows_[i];
    return Status::Ok;
}

Status InameTable::dump(char* buf, size_t cap, size_t* need) const {
    if (!buf) cap = 0;
    // The terminating NUL
    size_t total = 1;
    for (const GeasInameEntry& e : rows_) {
        int n = entryLine(e, nullptr, 0);
        if (n < 0) return Status::OOM;
        total += static_cast<size_t>(n);
    }
    *need = total;
    if (cap < total) return Status::OOM;
    size_t off = 0;
    for (const GeasInameEntry& e : rows_) {
        int n = entryLine(e, buf + off, cap - off);
        if (n < 0 || static_cast<size_t>(n) >= cap - off) return Status::OOM;
        off += static_cast<size_t>(n);
    }
    buf[off] = '\0';
    return Status::Ok;
}

void InameTable::freeAll() {
    for (const GeasInameEntry& e : rows_) {
        if (e.kind == GEAS_INAME_CONTRACT) free(const_cast<char*>(e.mangled));
    }
    rows_.freeAll();
}

}  // namespace geas::rt
