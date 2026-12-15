// The public symbols the C++ engine answers before their parts arrive, so
// the library carries every symbol geas.h, geas_wire.h, and geas_store.h
// declare and any host links against it. Each answers GEAS_ERR_STATE or its
// return type's zero value. A part that lands deletes its entries here and
// in the list below, and the list stays the record of what is still owed
//
// runtime (7):
//   geas_instance_tick geas_pledge_bind geas_pledge_bind_user geas_runtime_set_event_hook
//   geas_runtime_start_ticker geas_runtime_stop_ticker geas_runtime_tick
// pool and receipts (8):
//   geas_cancel_requested geas_contract_request_cancel geas_future_poll geas_future_release
//   geas_future_wait geas_pledge_fulfill geas_pledge_fulfill_sync geas_process_run
// workflow (15):
//   geas_contract_term_lapsed geas_partial_count geas_partial_error geas_partial_lapsed
//   geas_partial_name geas_partial_nerrors geas_partial_remedy_count geas_partial_remedy_error
//   geas_partial_remedy_lapsed geas_partial_remedy_name geas_partial_remedy_status
//   geas_partial_value geas_remedy_state geas_signal geas_signal_payload
// course (9):
//   geas_course_await geas_course_call geas_course_checkpoint geas_course_info geas_course_now
//   geas_course_select geas_course_sleep geas_course_together geas_course_wait
// handoff (7):
//   geas_contract_release geas_contract_set_autopark geas_instance_claim geas_instance_park
//   geas_instance_park_v geas_instance_resume geas_instance_resume_v
// store (35):
//   geas_store_agg_any geas_store_begin geas_store_close geas_store_commit geas_store_count_any
//   geas_store_count_where geas_store_delete geas_store_error geas_store_exec
//   geas_store_exec_params geas_store_find geas_store_insert geas_store_native geas_store_open
//   geas_store_open_rt geas_store_park_get geas_store_park_put geas_store_park_take
//   geas_store_query geas_store_query_eq geas_store_query_ordered geas_store_query_page
//   geas_store_query_where geas_store_reconcile geas_store_rollback geas_store_row_delete
//   geas_store_row_find geas_store_row_insert geas_store_row_update geas_store_sqlite_backend
//   geas_store_sum_any geas_store_sum_where geas_store_update geas_store_register_backend
//   geas_store_select

#include <geas/geas.h>
#include <geas/geas_store.h>

#include "status.hpp"

// ---- runtime ----

GEAS_EXPORT GeasStatus geas_instance_tick(GeasContract*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_pledge_bind(GeasRuntime*, const char*, GeasPledgeFn) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_pledge_bind_user(GeasRuntime*, const char*, GeasPledgeUserFn, void*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_runtime_set_event_hook(GeasRuntime*, GeasEventFn, void*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_runtime_start_ticker(GeasRuntime*, uint32_t) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_runtime_stop_ticker(GeasRuntime*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_runtime_tick(GeasRuntime*) {
    return GEAS_ERR_STATE;
}

// ---- pool and receipts ----

GEAS_EXPORT int geas_cancel_requested(void*) {
    return 0;
}

GEAS_EXPORT GeasStatus geas_contract_request_cancel(GeasContract*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_future_poll(GeasFuture*, int*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_future_release(GeasFuture*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_future_wait(GeasFuture*, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasFuture* geas_pledge_fulfill(GeasContract*, const char*, const GeasValue*, size_t, const GeasRef*, size_t) {
    return nullptr;
}

GEAS_EXPORT GeasStatus geas_pledge_fulfill_sync(GeasContract*, const char*, const GeasValue*, size_t, const GeasRef*, size_t, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_process_run(void*, const GeasValue*, size_t, GeasValue*) {
    return GEAS_ERR_STATE;
}

// ---- workflow ----

GEAS_EXPORT int geas_contract_term_lapsed(GeasContract*) {
    return 0;
}

GEAS_EXPORT size_t geas_partial_count(GeasContract*, GeasItemState) {
    return 0;
}

GEAS_EXPORT GeasStatus geas_partial_error(GeasContract*, size_t, const char**, const GeasValue**) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT int geas_partial_lapsed(GeasContract*, const char*) {
    return 0;
}

GEAS_EXPORT const char* geas_partial_name(GeasContract*, GeasItemState, size_t) {
    return nullptr;
}

GEAS_EXPORT size_t geas_partial_nerrors(GeasContract*) {
    return 0;
}

GEAS_EXPORT size_t geas_partial_remedy_count(GeasContract*) {
    return 0;
}

GEAS_EXPORT GeasStatus geas_partial_remedy_error(GeasContract*, size_t, const GeasValue**) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT int geas_partial_remedy_lapsed(GeasContract*, size_t) {
    return 0;
}

GEAS_EXPORT const char* geas_partial_remedy_name(GeasContract*, size_t) {
    return nullptr;
}

GEAS_EXPORT GeasStatus geas_partial_remedy_status(GeasContract*, size_t) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_partial_value(GeasContract*, GeasContract*, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasRemedyState geas_remedy_state(GeasContract*, const char*) {
    return GEAS_REMEDY_IDLE;
}

GEAS_EXPORT GeasStatus geas_signal(GeasContract*, const char*, const GeasValue*, size_t) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_signal_payload(GeasContract*, const char*, const GeasValue**) {
    return GEAS_ERR_STATE;
}

// ---- course ----

GEAS_EXPORT GeasStatus geas_course_await(void*, GeasCourseFrame*, uint32_t, int, int64_t, uint32_t*, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_course_call(void*, GeasCourseFrame*, uint32_t, const GeasValue*, size_t, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_course_checkpoint(void*, GeasCourseFrame*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_course_info(GeasContract*, GeasCourseInfo*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT int64_t geas_course_now(void*) {
    return 0;
}

GEAS_EXPORT GeasStatus geas_course_select(void*, GeasCourseFrame*, const GeasCourseArm*, size_t, uint32_t*, uint32_t*, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_course_sleep(void*, GeasCourseFrame*, int64_t, uint32_t*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_course_together(void*, GeasCourseFrame*, const GeasCourseCall*, size_t, uint32_t*, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_course_wait(GeasContract*, int64_t, GeasCourseInfo*) {
    return GEAS_ERR_STATE;
}

// ---- handoff ----

GEAS_EXPORT GeasStatus geas_contract_release(GeasContract*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_contract_set_autopark(GeasContract*, const char*, const char*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_instance_claim(GeasRuntime*, const char*, const char*, uint64_t, GeasContract**) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_instance_park(GeasContract*, const char*, const char*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_instance_park_v(GeasContract*, const GeasValue*, const GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_instance_resume(GeasRuntime*, const char*, const char*, uint64_t, GeasContract**) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_instance_resume_v(GeasRuntime*, const GeasValue*, const GeasValue*, uint64_t, GeasContract**) {
    return GEAS_ERR_STATE;
}

// ---- store ----

GEAS_EXPORT GeasStatus geas_store_agg_any(GeasContract*, const GeasSchemaDesc*, uint32_t, uint32_t, const GeasStoreTerm*, const uint32_t*, uint32_t, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_begin(GeasStore*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT void geas_store_close(GeasStore*) {}

GEAS_EXPORT GeasStatus geas_store_commit(GeasStore*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_count_any(GeasContract*, const GeasSchemaDesc*, const GeasStoreTerm*, const uint32_t*, uint32_t, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_count_where(GeasContract*, const GeasSchemaDesc*, const GeasStoreTerm*, uint32_t, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_delete(GeasContract*, const GeasSchemaDesc*, const GeasValue*, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT const char* geas_store_error(GeasStore*) {
    return nullptr;
}

GEAS_EXPORT GeasStatus geas_store_exec(GeasStore*, const char*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_exec_params(GeasStore*, const char*, const GeasValue*, size_t, uint64_t*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_find(GeasContract*, const GeasSchemaDesc*, const GeasValue*, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_insert(GeasContract*, const GeasSchemaDesc*, const GeasValue*, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT void* geas_store_native(GeasStore*) {
    return nullptr;
}

GEAS_EXPORT GeasStatus geas_store_open(const char*, GeasStore**) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_open_rt(GeasRuntime*, const char*, GeasStore**) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_park_get(GeasStore*, const GeasString*, const GeasStoreAlloc*, GeasStoreParkRow*, int*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_park_put(GeasStore*, const GeasStoreParkRow*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_park_take(GeasStore*, const GeasStoreParkRow*, int*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_query(GeasStore*, const char*, const GeasValue*, size_t, const uint32_t*, const GeasString*, size_t, const GeasStoreAlloc*, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_query_eq(GeasContract*, const GeasSchemaDesc*, uint32_t, const GeasValue*, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_query_ordered(GeasContract*, const GeasSchemaDesc*, const GeasStoreTerm*, uint32_t, uint32_t, uint32_t, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_query_page(GeasContract*, const GeasSchemaDesc*, const GeasStoreTerm*, uint32_t, uint32_t, uint32_t, const GeasValue*, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_query_where(GeasContract*, const GeasSchemaDesc*, const GeasStoreTerm*, uint32_t, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_reconcile(GeasStore*, const GeasSchemaDesc*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_rollback(GeasStore*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_row_delete(GeasStore*, const GeasSchemaDesc*, const GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_row_find(GeasStore*, const GeasSchemaDesc*, const GeasValue*, const GeasStoreAlloc*, GeasValue*, int*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_row_insert(GeasStore*, const GeasSchemaDesc*, const GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_row_update(GeasStore*, const GeasSchemaDesc*, const GeasValue*, const GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT const GeasStoreBackend* geas_store_sqlite_backend(void) {
    return nullptr;
}

GEAS_EXPORT GeasStatus geas_store_sum_any(GeasContract*, const GeasSchemaDesc*, uint32_t, const GeasStoreTerm*, const uint32_t*, uint32_t, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_sum_where(GeasContract*, const GeasSchemaDesc*, uint32_t, const GeasStoreTerm*, uint32_t, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_update(GeasContract*, const GeasSchemaDesc*, const GeasValue*, const GeasValue*, GeasValue*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_register_backend(GeasRuntime*, const char*, const GeasStoreBackend*, void*) {
    return GEAS_ERR_STATE;
}

GEAS_EXPORT GeasStatus geas_store_select(GeasContract*, const GeasSchemaDesc*, const GeasStoreTerm*, const uint32_t*, uint32_t, uint32_t, uint32_t, const GeasValue*, GeasValue*) {
    return GEAS_ERR_STATE;
}
