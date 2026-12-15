// The iname table: one entry per registered contract and one per pledge
// carrying a mangled name, kept sorted by mangled name so a lookup is a
// binary search and the dump is byte stable. A contract entry's mangled name
// is heap the table owns; a pledge entry borrows its descriptor's string.
// The table takes no lock of its own, the runtime lock guards it
#pragma once

#include <geas/geas.h>

#include <cstddef>

#include "buf.hpp"
#include "status.hpp"

namespace geas::rt {

class InameTable {
public:
    // Adds the contract entry and one per mangled pledge, all or nothing.
    // Name for a mangled name already present, OOM when the table or a name
    // cannot be had
    Status registerContract(const GeasContractDesc& d);

    // Copies the entry under mangled into out; Name on a miss
    Status lookup(const char* mangled, GeasInameEntry* out) const;

    size_t count() const { return rows_.size(); }

    // Copies the entry at i into out; Name past the end
    Status at(size_t i, GeasInameEntry* out) const;

    // The canonical text, the size protocol of geas_iname_dump
    Status dump(char* buf, size_t cap, size_t* need) const;

    void freeAll();

private:
    bool find(const char* mangled, size_t* pos) const;
    Status insert(const GeasInameEntry& e);
    void removeContract(const char* contract);

    Buf<GeasInameEntry> rows_;
};

}  // namespace geas::rt
