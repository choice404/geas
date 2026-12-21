// The store half of the instance's row Store calls: find, the four row
// queries, the grouped select, and the three writes. Each runs the C
// runtime's checks in its order and lands Ok(value) on the instance heap,
// a backend failure riding the status and never a value
#include <cstdlib>
#include <cstring>

#include "contract.hpp"
#include "storeinst.hpp"
#include "values.hpp"

namespace geas::rt {

namespace {

uint8_t* instanceStoreBytes(void* ctx, uint64_t n) {
    return instanceBytes(static_cast<GeasContract*>(ctx), n);
}

void zeroOut(GeasValue* out) {
    memset(static_cast<void*>(out), 0, sizeof(*out));
}

GeasValue unitValue() {
    GeasValue unit;
    memset(static_cast<void*>(&unit), 0, sizeof(unit));
    unit.ty = GEAS_TY_UNIT;
    return unit;
}

// The record a write binds, nullptr unless it is a record of the schema's
// width
const GeasValue* rowParams(const GeasSchemaDesc& s, const GeasValue* row) {
    if (!row || row->ty != GEAS_TY_RECORD) return nullptr;
    if (row->as.list.len != s.ncols) return nullptr;
    return static_cast<const GeasValue*>(row->as.list.data);
}

// Runs the row query in q over params onto c's heap and lands Ok(rows)
Status runRows(GeasContract* c, GeasStore& s, const GeasSchemaDesc& schema, SqlText& q,
               const GeasValue* params, size_t nparams, GeasValue* out) {
    Owned<uint32_t> types(static_cast<uint32_t*>(malloc(schema.ncols * sizeof(uint32_t))));
    const char* sql = q.text();
    if (!sql || !types || !params) {
        q.freeAll();
        return Status::OOM;
    }
    for (uint32_t i = 0; i < schema.ncols; i++) types[i] = schema.cols[i].ty;
    GeasStoreAlloc alloc = instanceAlloc(c);
    GeasValue rows;
    Status st = storeQuery(s, sql, params, nparams, types.get(), schema.ncols, &alloc, rows);
    q.freeAll();
    if (st != Status::Ok) return st;
    return storeOk(c, rows, *out);
}

}  // namespace

// ---- what the halves share ----

GeasStoreAlloc instanceAlloc(GeasContract* c) {
    return GeasStoreAlloc{instanceStoreBytes, c};
}

bool schemaOwned(const GeasContractDesc* d, const GeasSchemaDesc* schema) {
    if (!d || !d->schemas || d->nschemas == 0) return false;
    auto at = reinterpret_cast<uintptr_t>(schema);
    auto first = reinterpret_cast<uintptr_t>(d->schemas);
    if (at < first) return false;
    uintptr_t offset = at - first;
    if (offset % sizeof(GeasSchemaDesc) != 0) return false;
    return offset / sizeof(GeasSchemaDesc) < d->nschemas;
}

Status checkTerms(const GeasSchemaDesc& s, const GeasStoreTerm* terms, uint32_t nterms) {
    for (uint32_t i = 0; i < nterms; i++) {
        if (terms[i].col >= s.ncols) return Status::Type;
        if (terms[i].cmp > GEAS_CMP_GE) return Status::Type;
        if (!terms[i].value) return Status::Type;
        if (terms[i].value->ty != s.cols[terms[i].col].ty) return Status::Type;
    }
    return Status::Ok;
}

Status groupTotal(const uint32_t* groupLens, uint32_t ngroups, uint32_t& total) {
    total = 0;
    for (uint32_t g = 0; g < ngroups; g++) {
        if (groupLens[g] == 0) return Status::Type;
        if (UINT32_MAX - total < groupLens[g]) return Status::Type;
        total += groupLens[g];
    }
    return Status::Ok;
}

GeasValue* termParams(const GeasStoreTerm* terms, uint32_t nterms, const GeasValue* limit) {
    size_t n = static_cast<size_t>(nterms) + (limit ? 1 : 0);
    auto* params = static_cast<GeasValue*>(malloc((n ? n : 1) * sizeof(GeasValue)));
    if (!params) return nullptr;
    for (uint32_t i = 0; i < nterms; i++) params[i] = *terms[i].value;
    if (limit) params[nterms] = *limit;
    return params;
}

Status storeOk(GeasContract* c, const GeasValue& payload, GeasValue& out) {
    GeasValue* box = instanceBox(c);
    if (!box) return Status::OOM;
    *box = payload;
    memset(static_cast<void*>(&out), 0, sizeof(out));
    out.ty = GEAS_TY_RESULT;
    out.tag = 0;
    out.as.box = box;
    return Status::Ok;
}

// ---- find and the row queries ----

Status storeFind(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                 const GeasValue* key, GeasValue* out) {
    if (!schema || !key || !out) return Status::Type;
    if (!schemaOwned(c->desc, schema)) return Status::Type;
    zeroOut(out);
    if (!s || schema->ncols == 0) return Status::Store;
    GeasStoreAlloc alloc = instanceAlloc(c);
    GeasValue row;
    int isFound = 0;
    Status st = schemaUsable(schema) ? storeRowFind(*s, *schema, *key, alloc, row, isFound)
                                     : Status::Type;
    if (st != Status::Ok) return st;
    GeasValue opt;
    memset(static_cast<void*>(&opt), 0, sizeof(opt));
    opt.ty = GEAS_TY_OPTION;
    if (isFound) {
        GeasValue* box = instanceBox(c);
        if (!box) return Status::OOM;
        *box = row;
        opt.tag = 1;
        opt.as.box = box;
    }
    return storeOk(c, opt, *out);
}

Status storeQueryEq(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema, uint32_t col,
                    const GeasValue* value, GeasValue* out) {
    if (!schema || !value || !out) return Status::Type;
    if (!schemaOwned(c->desc, schema)) return Status::Type;
    zeroOut(out);
    if (schema->ncols == 0 || col >= schema->ncols) return Status::Type;
    if (value->ty != schema->cols[col].ty) return Status::Type;
    if (!s) return Status::Store;
    SqlText q;
    sqlSelectEq(q, *schema, col);
    return runRows(c, *s, *schema, q, value, 1, out);
}

Status storeQueryWhere(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                       const GeasStoreTerm* terms, uint32_t nterms, GeasValue* out) {
    if (!schema || !terms || !out) return Status::Type;
    if (!schemaOwned(c->desc, schema)) return Status::Type;
    zeroOut(out);
    if (schema->ncols == 0 || nterms == 0) return Status::Type;
    Status st = checkTerms(*schema, terms, nterms);
    if (st != Status::Ok) return st;
    if (!s) return Status::Store;
    SqlText q;
    sqlSelectWhere(q, *schema, terms, nterms);
    Owned<GeasValue> params(termParams(terms, nterms, nullptr));
    return runRows(c, *s, *schema, q, params.get(), nterms, out);
}

namespace {

// The checks query_ordered and query_page share past the NULL pointers
Status checkOrdered(const GeasSchemaDesc& schema, const GeasStoreTerm* terms, uint32_t nterms,
                    uint32_t orderCol, uint32_t orderDesc) {
    if (schema.ncols == 0 || nterms == 0) return Status::Type;
    Status st = checkTerms(schema, terms, nterms);
    if (st != Status::Ok) return st;
    if (orderCol >= schema.ncols) return Status::Type;
    return orderDesc > 1 ? Status::Type : Status::Ok;
}

}  // namespace

Status storeQueryOrdered(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                         const GeasStoreTerm* terms, uint32_t nterms, uint32_t orderCol,
                         uint32_t orderDesc, GeasValue* out) {
    if (!schema || !terms || !out) return Status::Type;
    if (!schemaOwned(c->desc, schema)) return Status::Type;
    zeroOut(out);
    Status st = checkOrdered(*schema, terms, nterms, orderCol, orderDesc);
    if (st != Status::Ok) return st;
    if (!s) return Status::Store;
    SqlText q;
    sqlSelectOrdered(q, *schema, terms, nterms, orderCol, orderDesc, false);
    Owned<GeasValue> params(termParams(terms, nterms, nullptr));
    return runRows(c, *s, *schema, q, params.get(), nterms, out);
}

Status storeQueryPage(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                      const GeasStoreTerm* terms, uint32_t nterms, uint32_t orderCol,
                      uint32_t orderDesc, const GeasValue* limit, GeasValue* out) {
    if (!schema || !terms || !limit || !out) return Status::Type;
    if (!schemaOwned(c->desc, schema)) return Status::Type;
    zeroOut(out);
    Status st = checkOrdered(*schema, terms, nterms, orderCol, orderDesc);
    if (st != Status::Ok) return st;
    if (limit->ty != GEAS_TY_INT || limit->as.i < 0) return Status::Type;
    if (!s) return Status::Store;
    SqlText q;
    sqlSelectOrdered(q, *schema, terms, nterms, orderCol, orderDesc, true);
    Owned<GeasValue> params(termParams(terms, nterms, limit));
    return runRows(c, *s, *schema, q, params.get(), static_cast<size_t>(nterms) + 1, out);
}

namespace {

// The order and limit checks of select, past the terms
Status checkSelectTail(const GeasSchemaDesc& schema, uint32_t total, uint32_t orderCol,
                       uint32_t orderDesc, const GeasValue* limit) {
    if (orderCol == storeNoOrder) {
        if (limit) return Status::Type;
    } else {
        if (orderCol >= schema.ncols) return Status::Type;
        if (orderDesc > 1) return Status::Type;
    }
    if (!limit) return Status::Ok;
    if (limit->ty != GEAS_TY_INT || limit->as.i < 0) return Status::Type;
    return total == UINT32_MAX ? Status::Type : Status::Ok;
}

}  // namespace

Status storeSelect(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                   const GeasStoreTerm* terms, const uint32_t* groupLens, uint32_t ngroups,
                   uint32_t orderCol, uint32_t orderDesc, const GeasValue* limit,
                   GeasValue* out) {
    if (!schema || !terms || !groupLens || !out) return Status::Type;
    if (!schemaOwned(c->desc, schema)) return Status::Type;
    zeroOut(out);
    if (schema->ncols == 0 || ngroups == 0) return Status::Type;
    uint32_t total = 0;
    Status st = groupTotal(groupLens, ngroups, total);
    if (st == Status::Ok) st = checkTerms(*schema, terms, total);
    if (st == Status::Ok) st = checkSelectTail(*schema, total, orderCol, orderDesc, limit);
    if (st != Status::Ok) return st;
    if (!s) return Status::Store;
    SqlText q;
    sqlSelectAny(q, *schema, terms, groupLens, ngroups, orderCol, orderDesc, limit != nullptr);
    Owned<GeasValue> params(termParams(terms, total, limit));
    size_t nparams = static_cast<size_t>(total) + (limit ? 1 : 0);
    return runRows(c, *s, *schema, q, params.get(), nparams, out);
}

// ---- the writes ----

Status storeInsert(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                   const GeasValue* row, GeasValue* out) {
    if (!schema || !row || !out) return Status::Type;
    if (!schemaOwned(c->desc, schema)) return Status::Type;
    zeroOut(out);
    const GeasValue* params = rowParams(*schema, row);
    if (!params) return Status::Type;
    if (!s) return Status::Store;
    Status st = schemaUsable(schema) ? storeRowInsert(*s, *schema, params) : Status::Type;
    if (st != Status::Ok) return st;
    return storeOk(c, unitValue(), *out);
}

Status storeUpdate(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                   const GeasValue* key, const GeasValue* row, GeasValue* out) {
    if (!schema || !key || !row || !out) return Status::Type;
    if (!schemaOwned(c->desc, schema)) return Status::Type;
    zeroOut(out);
    const GeasValue* params = rowParams(*schema, row);
    if (!params) return Status::Type;
    if (!s) return Status::Store;
    Status st = schemaUsable(schema) ? storeRowUpdate(*s, *schema, *key, params) : Status::Type;
    if (st != Status::Ok) return st;
    return storeOk(c, unitValue(), *out);
}

Status storeDelete(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                   const GeasValue* key, GeasValue* out) {
    if (!schema || !key || !out) return Status::Type;
    if (!schemaOwned(c->desc, schema)) return Status::Type;
    zeroOut(out);
    if (!s || schema->ncols == 0) return Status::Store;
    Status st = schemaUsable(schema) ? storeRowDelete(*s, *schema, *key) : Status::Type;
    if (st != Status::Ok) return st;
    return storeOk(c, unitValue(), *out);
}

}  // namespace geas::rt
