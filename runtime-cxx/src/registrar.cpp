// The registrar. The runtime keeps its own copy of the top level descriptor,
// as many bytes as the caller says it has and zero past that, so a module
// built before a tail addition is never read past its end and every later
// field reads as absent. The tables the copy points at stay the module's.
// Every check runs on the copy before the runtime lock is taken, then the
// freeze, the room, the name, and the iname entries decide under it, all or
// nothing
#include <dlfcn.h>

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "desc.hpp"
#include "owned.hpp"
#include "runtime.hpp"

namespace geas::rt {

namespace {

using RegisterFn = GeasStatus (*)(GeasRuntime*);

constexpr size_t endOf(size_t offset, size_t size) {
    return offset + size;
}

// Every field of a tail the reported size does not reach reads as absent
void trimTails(GeasContractDesc& own, size_t size) {
    if (size < endOf(offsetof(GeasContractDesc, attrs), sizeof(own.attrs))) {
        own.nattrs = 0;
        own.attrs = nullptr;
    }
    if (size < endOf(offsetof(GeasContractDesc, course_hash), sizeof(own.course_hash)) ||
        !own.course_fn) {
        own.course_fn = nullptr;
        own.course_nslots = 0;
        own.course_hash = 0;
    }
    if (size < endOf(offsetof(GeasContractDesc, amends), sizeof(own.amends))) {
        own.namends = 0;
        own.amends = nullptr;
    }
    if (size < endOf(offsetof(GeasContractDesc, remedy_types), sizeof(own.remedy_types))) {
        own.ntypes = 0;
        own.types = nullptr;
        own.item_types = nullptr;
        own.vow_types = nullptr;
        own.remedy_types = nullptr;
    }
    if (size < endOf(offsetof(GeasContractDesc, course_slot_types), sizeof(own.course_slot_types))) {
        own.course_slot_types = nullptr;
    }
    if (size < endOf(offsetof(GeasContractDesc, remedy_symbols), sizeof(own.remedy_symbols))) {
        own.pledge_symbols = nullptr;
        own.remedy_symbols = nullptr;
    }
}

// Every name a count says is there is set, read through the row's stride
bool namesPresent(const void* table, size_t stride, uint32_t n, size_t nameAt) {
    if (n == 0) return true;
    if (!table) return false;
    const auto* row = static_cast<const uint8_t*>(table);
    for (uint32_t i = 0; i < n; i++) {
        const char* name;
        memcpy(&name, row + static_cast<size_t>(i) * stride + nameAt, sizeof(name));
        if (!name) return false;
    }
    return true;
}

bool schemasPresent(const GeasContractDesc& d) {
    if (d.nschemas > 0 && !d.schemas) return false;
    for (uint32_t i = 0; i < d.nschemas; i++) {
        const GeasSchemaDesc& sd = d.schemas[i];
        if (!sd.table) return false;
        if (!namesPresent(sd.cols, sizeof(GeasSchemaCol), sd.ncols,
                          offsetof(GeasSchemaCol, name))) {
            return false;
        }
    }
    return true;
}

Status validateStructure(const GeasContractDesc& d) {
    if (!namesPresent(d.pledges, sizeof(GeasPledgeDesc), d.npledges, offsetof(GeasPledgeDesc, name)) ||
        !namesPresent(d.vows, sizeof(GeasVowDesc), d.nvows, offsetof(GeasVowDesc, name)) ||
        !namesPresent(d.remedies, sizeof(GeasRemedyDesc), d.nremedies, offsetof(GeasRemedyDesc, name)) ||
        !namesPresent(d.attrs, sizeof(GeasAttrDesc), d.nattrs, offsetof(GeasAttrDesc, name))) {
        return Status::Type;
    }
    if (d.natoms > 0 && !d.atoms) return Status::Type;
    if (d.nfulfill > 0 && !d.req_fulfill) return Status::Type;
    if (d.npartial > 0 && !d.req_partial) return Status::Type;
    if (d.nbreak > 0 && !d.req_break) return Status::Type;
    if (d.namends > 0 && !d.amends) return Status::Type;
    if (!schemasPresent(d)) return Status::Type;
    return Status::Ok;
}

Status validateCopy(const GeasContractDesc& d) {
    Status st = validateStructure(d);
    if (st == Status::Ok) st = validateAttrs(d);
    if (st == Status::Ok) st = validateAmends(d);
    if (st == Status::Ok) st = validateTypes(d);
    if (st == Status::Ok) st = validateSlotTypes(d);
    if (st == Status::Ok) st = validateSymbols(d);
    return st;
}

// The freeze, the room, the name, and the iname entries, under the lock
Status commitLocked(GeasRuntime& rt, GeasContractDesc* own) {
    if (rt.isFrozen) return Status::State;
    Status st = rt.descs.reserve(rt.descs.size() + 1);
    if (st != Status::Ok) return st;
    if (findDesc(rt, own->name)) return Status::Name;
    st = rt.inames.registerContract(*own);
    if (st != Status::Ok) return st;
    return rt.descs.push(own);
}

}  // namespace

Status registerContract(GeasRuntime& rt, const GeasContractDesc& desc, size_t size) {
    if (size < GEAS_CONTRACT_DESC_V1_SIZE) return Status::Type;
    if (!desc.name) return Status::Type;
    Owned<GeasContractDesc> own(allocZeroed<GeasContractDesc>());
    if (!own) return Status::OOM;
    memcpy(own.get(), &desc, size < sizeof(GeasContractDesc) ? size : sizeof(GeasContractDesc));
    trimTails(*own, size);
    Status st = validateCopy(*own);
    if (st != Status::Ok) return st;
    rt.lock.lock();
    st = commitLocked(rt, own.get());
    rt.lock.unlock();
    if (st == Status::Ok) own.release();
    return st;
}

Status loadModule(GeasRuntime& rt, const char* path) {
    rt.lock.lock();
    bool isFrozen = rt.isFrozen;
    Status grown = rt.modules.reserve(rt.modules.size() + 1);
    rt.lock.unlock();
    if (isFrozen) return Status::State;
    if (grown != Status::Ok) return grown;
    void* handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!handle) return Status::Load;
    void* sym = dlsym(handle, "geas_module_register");
    if (!sym) {
        dlclose(handle);
        return Status::Load;
    }
    RegisterFn reg = nullptr;
    memcpy(&reg, &sym, sizeof(reg));
    Status st = fromC(reg(&rt));
    if (st != Status::Ok) {
        dlclose(handle);
        return st;
    }
    rt.lock.lock();
    st = rt.modules.push(handle);
    rt.lock.unlock();
    // The contracts point into the image, so it stays mapped either way
    if (st != Status::Ok) fprintf(stderr, "[libgeasrt] module %s kept open without its handle\n", path);
    return st;
}

}  // namespace geas::rt
