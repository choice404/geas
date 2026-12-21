// The store half of the instance's aggregate Store calls: count and sum over
// an AND of terms or an OR of groups, and min, max, and avg over groups.
// Each reads its one row into a scratch arena and lands only the scalar it
// answers on the instance heap
#include <cstdlib>
#include <cstring>

#include "contract.hpp"
#include "storeinst.hpp"
#include "values.hpp"

namespace geas::rt {

// ---- the scratch arena ----

namespace {

uint8_t* scratchBytes(void* ctx, uint64_t n) {
    if (n > SIZE_MAX - sizeof(ScratchBlock)) return nullptr;
    auto* scratch = static_cast<Scratch*>(ctx);
    auto* block = static_cast<ScratchBlock*>(malloc(sizeof(ScratchBlock) + static_cast<size_t>(n)));
    if (!block) return nullptr;
    block->next = scratch->blocks;
    scratch->blocks = block;
    return reinterpret_cast<uint8_t*>(block + 1);
}

GeasValue scalarValue(uint32_t ty) {
    GeasValue v;
    memset(static_cast<void*>(&v), 0, sizeof(v));
    v.ty = ty;
    return v;
}

// Runs the one row query in q over params into scratch, rows the result
Status runScratch(GeasStore& s, SqlText& q, const GeasValue* params, uint32_t nparams,
                  const uint32_t* types, size_t ntypes, Scratch& scratch, GeasValue& rows) {
    const char* sql = q.text();
    Status st = Status::OOM;
    if (sql && params) {
        GeasStoreAlloc alloc = scratchAlloc(scratch);
        st = storeQuery(s, sql, params, nparams, types, ntypes, &alloc, rows);
    }
    q.freeAll();
    return st;
}

// Lands Ok(n) for a count row, Store for any other answer
Status landCount(GeasContract* c, const GeasValue& rows, GeasValue* out) {
    const GeasValue* field = singleRow(rows, 1);
    if (!field || field[0].ty != GEAS_TY_INT) return Status::Store;
    GeasValue count = scalarValue(GEAS_TY_INT);
    count.as.i = field[0].as.i;
    return storeOk(c, count, *out);
}

// Lands Ok(sum) of the column's type, Store for any other answer
Status landSum(GeasContract* c, const GeasValue& rows, uint32_t sumTy, GeasValue* out) {
    const GeasValue* field = singleRow(rows, 1);
    if (!field || field[0].ty != sumTy) return Status::Store;
    GeasValue sum = scalarValue(sumTy);
    if (sumTy == GEAS_TY_INT) sum.as.i = field[0].as.i;
    else sum.as.f = field[0].as.f;
    return storeOk(c, sum, *out);
}

Status runCount(GeasContract* c, GeasStore& s, SqlText& q, const GeasStoreTerm* terms,
                uint32_t nterms, GeasValue* out) {
    static constexpr uint32_t types[1] = {GEAS_TY_INT};
    Owned<GeasValue> params(termParams(terms, nterms, nullptr));
    Scratch scratch = {nullptr};
    GeasValue rows;
    Status st = runScratch(s, q, params.get(), nterms, types, 1, scratch, rows);
    if (st == Status::Ok) st = landCount(c, rows, out);
    scratchFree(scratch);
    return st;
}

Status runSum(GeasContract* c, GeasStore& s, SqlText& q, uint32_t sumTy,
              const GeasStoreTerm* terms, uint32_t nterms, GeasValue* out) {
    uint32_t types[1] = {sumTy};
    Owned<GeasValue> params(termParams(terms, nterms, nullptr));
    Scratch scratch = {nullptr};
    GeasValue rows;
    Status st = runScratch(s, q, params.get(), nterms, types, 1, scratch, rows);
    if (st == Status::Ok) st = landSum(c, rows, sumTy, out);
    scratchFree(scratch);
    return st;
}

// The column a sum reads, TYPE unless it is an Int or Float column
Status sumColumn(const GeasSchemaDesc& schema, uint32_t sumCol, uint32_t& sumTy) {
    if (sumCol >= schema.ncols) return Status::Type;
    sumTy = schema.cols[sumCol].ty;
    return sumTy == GEAS_TY_INT || sumTy == GEAS_TY_FLOAT ? Status::Ok : Status::Type;
}

// The checks every grouped form runs past the NULL pointers and out zeroed
Status checkGroups(const GeasSchemaDesc& schema, const GeasStoreTerm* terms,
                   const uint32_t* groupLens, uint32_t ngroups, uint32_t& total) {
    Status st = groupTotal(groupLens, ngroups, total);
    if (st != Status::Ok) return st;
    return checkTerms(schema, terms, total);
}

// Some(avg) from the count and sum row, None for no match
Status landAvg(GeasContract* c, const GeasValue& rows, uint32_t aggTy, GeasValue& opt) {
    const GeasValue* field = singleRow(rows, 2);
    if (!field || field[0].ty != GEAS_TY_INT || field[1].ty != aggTy) return Status::Store;
    if (field[0].as.i == 0) return Status::Ok;
    GeasValue* box = instanceBox(c);
    if (!box) return Status::OOM;
    *box = scalarValue(GEAS_TY_FLOAT);
    double sum = aggTy == GEAS_TY_INT ? static_cast<double>(field[1].as.i) : field[1].as.f;
    box->as.f = sum / static_cast<double>(field[0].as.i);
    opt.tag = 1;
    opt.as.box = box;
    return Status::Ok;
}

// Some(the value) from the extreme row, None for no row
Status landExtreme(GeasContract* c, const GeasValue& rows, uint32_t aggTy, GeasValue& opt) {
    if (rows.ty != GEAS_TY_LIST || rows.as.list.len > 1) return Status::Store;
    if (rows.as.list.len && !rows.as.list.data) return Status::Store;
    if (rows.as.list.len == 0) return Status::Ok;
    const GeasValue* field = singleRow(rows, 1);
    if (!field || field[0].ty != aggTy) return Status::Store;
    GeasValue* box = instanceBox(c);
    if (!box) return Status::OOM;
    Status st = deepCopy(c, field[0], *box);
    if (st != Status::Ok) return st;
    opt.tag = 1;
    opt.as.box = box;
    return Status::Ok;
}

// The checks of agg_any past out zeroed, aggTy the column's tag
Status checkAgg(const GeasSchemaDesc& schema, uint32_t agg, uint32_t aggCol,
                const GeasStoreTerm* terms, const uint32_t* groupLens, uint32_t ngroups,
                uint32_t& total, uint32_t& aggTy) {
    if (schema.ncols == 0 || ngroups == 0) return Status::Type;
    if (agg > GEAS_AGG_AVG) return Status::Type;
    Status st = checkGroups(schema, terms, groupLens, ngroups, total);
    if (st != Status::Ok) return st;
    if (aggCol >= schema.ncols) return Status::Type;
    aggTy = schema.cols[aggCol].ty;
    bool isNumeric = aggTy == GEAS_TY_INT || aggTy == GEAS_TY_FLOAT;
    return agg == GEAS_AGG_AVG && !isNumeric ? Status::Type : Status::Ok;
}

}  // namespace

GeasStoreAlloc scratchAlloc(Scratch& scratch) {
    return GeasStoreAlloc{scratchBytes, &scratch};
}

void scratchFree(Scratch& scratch) {
    ScratchBlock* block = scratch.blocks;
    while (block) {
        ScratchBlock* next = block->next;
        free(block);
        block = next;
    }
    scratch.blocks = nullptr;
}

const GeasValue* singleRow(const GeasValue& rows, uint64_t width) {
    if (rows.ty != GEAS_TY_LIST || rows.as.list.len != 1 || !rows.as.list.data) return nullptr;
    const auto* rec = static_cast<const GeasValue*>(rows.as.list.data);
    if (rec[0].ty != GEAS_TY_RECORD || rec[0].as.list.len != width || !rec[0].as.list.data) {
        return nullptr;
    }
    return static_cast<const GeasValue*>(rec[0].as.list.data);
}

// ---- count and sum ----

Status storeCountWhere(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                       const GeasStoreTerm* terms, uint32_t nterms, GeasValue* out) {
    if (!schema || !terms || !out) return Status::Type;
    if (!schemaOwned(c->desc, schema)) return Status::Type;
    memset(static_cast<void*>(out), 0, sizeof(*out));
    if (schema->ncols == 0 || nterms == 0) return Status::Type;
    Status st = checkTerms(*schema, terms, nterms);
    if (st != Status::Ok) return st;
    if (!s) return Status::Store;
    SqlText q;
    sqlCountWhere(q, *schema, terms, nterms);
    return runCount(c, *s, q, terms, nterms, out);
}

Status storeSumWhere(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                     uint32_t sumCol, const GeasStoreTerm* terms, uint32_t nterms,
                     GeasValue* out) {
    if (!schema || !terms || !out) return Status::Type;
    if (!schemaOwned(c->desc, schema)) return Status::Type;
    memset(static_cast<void*>(out), 0, sizeof(*out));
    if (schema->ncols == 0 || nterms == 0) return Status::Type;
    uint32_t sumTy = 0;
    Status st = checkTerms(*schema, terms, nterms);
    if (st == Status::Ok) st = sumColumn(*schema, sumCol, sumTy);
    if (st != Status::Ok) return st;
    if (!s) return Status::Store;
    SqlText q;
    sqlSumWhere(q, *schema, sumCol, terms, nterms);
    return runSum(c, *s, q, sumTy, terms, nterms, out);
}

Status storeCountAny(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema,
                     const GeasStoreTerm* terms, const uint32_t* groupLens, uint32_t ngroups,
                     GeasValue* out) {
    if (!schema || !terms || !groupLens || !out) return Status::Type;
    if (!schemaOwned(c->desc, schema)) return Status::Type;
    memset(static_cast<void*>(out), 0, sizeof(*out));
    if (schema->ncols == 0 || ngroups == 0) return Status::Type;
    uint32_t total = 0;
    Status st = checkGroups(*schema, terms, groupLens, ngroups, total);
    if (st != Status::Ok) return st;
    if (!s) return Status::Store;
    SqlText q;
    sqlCountAny(q, *schema, terms, groupLens, ngroups);
    return runCount(c, *s, q, terms, total, out);
}

Status storeSumAny(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema, uint32_t sumCol,
                   const GeasStoreTerm* terms, const uint32_t* groupLens, uint32_t ngroups,
                   GeasValue* out) {
    if (!schema || !terms || !groupLens || !out) return Status::Type;
    if (!schemaOwned(c->desc, schema)) return Status::Type;
    memset(static_cast<void*>(out), 0, sizeof(*out));
    if (schema->ncols == 0 || ngroups == 0) return Status::Type;
    uint32_t total = 0;
    uint32_t sumTy = 0;
    Status st = checkGroups(*schema, terms, groupLens, ngroups, total);
    if (st == Status::Ok) st = sumColumn(*schema, sumCol, sumTy);
    if (st != Status::Ok) return st;
    if (!s) return Status::Store;
    SqlText q;
    sqlSumAny(q, *schema, sumCol, terms, groupLens, ngroups);
    return runSum(c, *s, q, sumTy, terms, total, out);
}

// ---- min, max, and avg ----

Status storeAggAny(GeasContract* c, GeasStore* s, const GeasSchemaDesc* schema, uint32_t agg,
                   uint32_t aggCol, const GeasStoreTerm* terms, const uint32_t* groupLens,
                   uint32_t ngroups, GeasValue* out) {
    if (!schema || !terms || !groupLens || !out) return Status::Type;
    if (!schemaOwned(c->desc, schema)) return Status::Type;
    memset(static_cast<void*>(out), 0, sizeof(*out));
    uint32_t total = 0;
    uint32_t aggTy = 0;
    Status st = checkAgg(*schema, agg, aggCol, terms, groupLens, ngroups, total, aggTy);
    if (st != Status::Ok) return st;
    if (!s) return Status::Store;
    bool isAvg = agg == GEAS_AGG_AVG;
    SqlText q;
    if (isAvg) sqlAvgAny(q, *schema, aggCol, terms, groupLens, ngroups);
    else sqlExtremeAny(q, *schema, aggCol, agg == GEAS_AGG_MAX, terms, groupLens, ngroups);
    uint32_t types[2] = {isAvg ? static_cast<uint32_t>(GEAS_TY_INT) : aggTy, aggTy};
    Owned<GeasValue> params(termParams(terms, total, nullptr));
    Scratch scratch = {nullptr};
    GeasValue rows;
    st = runScratch(*s, q, params.get(), total, types, isAvg ? 2 : 1, scratch, rows);
    GeasValue opt = scalarValue(GEAS_TY_OPTION);
    if (st == Status::Ok) st = isAvg ? landAvg(c, rows, aggTy, opt) : landExtreme(c, rows, aggTy, opt);
    if (st == Status::Ok) st = storeOk(c, opt, *out);
    scratchFree(scratch);
    return st;
}

}  // namespace geas::rt
