// The Store calls of geas_store.h whose ctx is an instance, each a shim over
// its store half in storeops.cpp or storeagg.cpp. A shim answers TYPE for a
// NULL ctx, takes the instance lock, and hands the half the connection it
// read under that lock, nullptr when the instance has none
#include <geas/geas_store.h>

#include "contract.hpp"
#include "status.hpp"
#include "store.hpp"

using namespace geas::rt;

namespace {

template <class Half>
GeasStatus onInstance(GeasContract* c, Half half) {
    if (!c) return GEAS_ERR_TYPE;
    InstanceGuard guard(c);
    return toC(half(c->store));
}

}  // namespace

// ---- find and the row queries ----

GEAS_EXPORT GeasStatus geas_store_find(GeasContract* c, const GeasSchemaDesc* schema,
                                       const GeasValue* key, GeasValue* out) {
    return onInstance(c, [&](GeasStore* s) { return storeFind(c, s, schema, key, out); });
}

GEAS_EXPORT GeasStatus geas_store_query_eq(GeasContract* c, const GeasSchemaDesc* schema,
                                           uint32_t col, const GeasValue* value, GeasValue* out) {
    return onInstance(c,
                      [&](GeasStore* s) { return storeQueryEq(c, s, schema, col, value, out); });
}

GEAS_EXPORT GeasStatus geas_store_query_where(GeasContract* c, const GeasSchemaDesc* schema,
                                              const GeasStoreTerm* terms, uint32_t nterms,
                                              GeasValue* out) {
    return onInstance(
        c, [&](GeasStore* s) { return storeQueryWhere(c, s, schema, terms, nterms, out); });
}

GEAS_EXPORT GeasStatus geas_store_query_ordered(GeasContract* c, const GeasSchemaDesc* schema,
                                                const GeasStoreTerm* terms, uint32_t nterms,
                                                uint32_t order_col, uint32_t order_desc,
                                                GeasValue* out) {
    return onInstance(c, [&](GeasStore* s) {
        return storeQueryOrdered(c, s, schema, terms, nterms, order_col, order_desc, out);
    });
}

GEAS_EXPORT GeasStatus geas_store_query_page(GeasContract* c, const GeasSchemaDesc* schema,
                                             const GeasStoreTerm* terms, uint32_t nterms,
                                             uint32_t order_col, uint32_t order_desc,
                                             const GeasValue* limit, GeasValue* out) {
    return onInstance(c, [&](GeasStore* s) {
        return storeQueryPage(c, s, schema, terms, nterms, order_col, order_desc, limit, out);
    });
}

GEAS_EXPORT GeasStatus geas_store_select(GeasContract* c, const GeasSchemaDesc* schema,
                                         const GeasStoreTerm* terms, const uint32_t* group_lens,
                                         uint32_t ngroups, uint32_t order_col,
                                         uint32_t order_desc, const GeasValue* limit,
                                         GeasValue* out) {
    return onInstance(c, [&](GeasStore* s) {
        return storeSelect(c, s, schema, terms, group_lens, ngroups, order_col, order_desc, limit,
                           out);
    });
}

// ---- count, sum, and the aggregates ----

GEAS_EXPORT GeasStatus geas_store_count_where(GeasContract* c, const GeasSchemaDesc* schema,
                                              const GeasStoreTerm* terms, uint32_t nterms,
                                              GeasValue* out) {
    return onInstance(
        c, [&](GeasStore* s) { return storeCountWhere(c, s, schema, terms, nterms, out); });
}

GEAS_EXPORT GeasStatus geas_store_sum_where(GeasContract* c, const GeasSchemaDesc* schema,
                                            uint32_t sum_col, const GeasStoreTerm* terms,
                                            uint32_t nterms, GeasValue* out) {
    return onInstance(c, [&](GeasStore* s) {
        return storeSumWhere(c, s, schema, sum_col, terms, nterms, out);
    });
}

GEAS_EXPORT GeasStatus geas_store_count_any(GeasContract* c, const GeasSchemaDesc* schema,
                                            const GeasStoreTerm* terms,
                                            const uint32_t* group_lens, uint32_t ngroups,
                                            GeasValue* out) {
    return onInstance(c, [&](GeasStore* s) {
        return storeCountAny(c, s, schema, terms, group_lens, ngroups, out);
    });
}

GEAS_EXPORT GeasStatus geas_store_sum_any(GeasContract* c, const GeasSchemaDesc* schema,
                                          uint32_t sum_col, const GeasStoreTerm* terms,
                                          const uint32_t* group_lens, uint32_t ngroups,
                                          GeasValue* out) {
    return onInstance(c, [&](GeasStore* s) {
        return storeSumAny(c, s, schema, sum_col, terms, group_lens, ngroups, out);
    });
}

GEAS_EXPORT GeasStatus geas_store_agg_any(GeasContract* c, const GeasSchemaDesc* schema,
                                          uint32_t agg, uint32_t agg_col,
                                          const GeasStoreTerm* terms, const uint32_t* group_lens,
                                          uint32_t ngroups, GeasValue* out) {
    return onInstance(c, [&](GeasStore* s) {
        return storeAggAny(c, s, schema, agg, agg_col, terms, group_lens, ngroups, out);
    });
}

// ---- the writes ----

GEAS_EXPORT GeasStatus geas_store_insert(GeasContract* c, const GeasSchemaDesc* schema,
                                         const GeasValue* row, GeasValue* out) {
    return onInstance(c, [&](GeasStore* s) { return storeInsert(c, s, schema, row, out); });
}

GEAS_EXPORT GeasStatus geas_store_update(GeasContract* c, const GeasSchemaDesc* schema,
                                         const GeasValue* key, const GeasValue* row,
                                         GeasValue* out) {
    return onInstance(c,
                      [&](GeasStore* s) { return storeUpdate(c, s, schema, key, row, out); });
}

GEAS_EXPORT GeasStatus geas_store_delete(GeasContract* c, const GeasSchemaDesc* schema,
                                         const GeasValue* key, GeasValue* out) {
    return onInstance(c, [&](GeasStore* s) { return storeDelete(c, s, schema, key, out); });
}
