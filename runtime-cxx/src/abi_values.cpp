// The value surface of geas.h. Each shim checks its pointers in the order
// the C runtime does, calls into values.hpp, and maps the status
#include <cstring>

#include "contract.hpp"
#include "status.hpp"
#include "values.hpp"

using namespace geas::rt;

GEAS_EXPORT uint8_t* geas_bytes(GeasContract* c, uint64_t n) {
    if (!c) return nullptr;
    return instanceBytes(c, n);
}

GEAS_EXPORT GeasValue* geas_box(GeasContract* c) {
    if (!c) return nullptr;
    return instanceBox(c);
}

GEAS_EXPORT GeasValue geas_string_copy(GeasContract* c, const uint8_t* utf8, uint64_t len) {
    return stringCopy(c, utf8, len);
}

GEAS_EXPORT GeasStatus geas_string_copy_into(GeasContract* c, const uint8_t* utf8, uint64_t len,
                                             GeasValue* out) {
    if (!c || !out) return GEAS_ERR_TYPE;
    return toC(stringCopyInto(c, utf8, len, *out));
}

GEAS_EXPORT GeasStatus geas_string_concat(GeasContract* c, const GeasValue* a, const GeasValue* b,
                                          GeasValue* out) {
    if (!c || !a || !b || !out) return GEAS_ERR_TYPE;
    return toC(stringConcat(c, *a, *b, *out));
}

GEAS_EXPORT int geas_string_eq(const GeasValue* a, const GeasValue* b) {
    if (!a || !b) return 0;
    return stringEq(*a, *b) ? 1 : 0;
}

GEAS_EXPORT GeasValue geas_bytes_copy(GeasContract* c, const uint8_t* ptr, uint64_t len) {
    return bytesCopy(c, ptr, len);
}

GEAS_EXPORT GeasStatus geas_bytes_copy_into(GeasContract* c, const uint8_t* ptr, uint64_t len,
                                            GeasValue* out) {
    if (!c || !out) return GEAS_ERR_TYPE;
    return toC(bytesCopyInto(c, ptr, len, *out));
}

GEAS_EXPORT GeasStatus geas_bytes_concat(GeasContract* c, const GeasValue* a, const GeasValue* b,
                                         GeasValue* out) {
    if (!c || !out) return GEAS_ERR_TYPE;
    return toC(bytesConcat(c, a, b, *out));
}

GEAS_EXPORT GeasStatus geas_bytes_from(GeasContract* c, const GeasValue* value, GeasValue* out) {
    if (!c || !value || !out) return GEAS_ERR_TYPE;
    return toC(bytesFrom(c, *value, *out));
}

GEAS_EXPORT GeasStatus geas_bytes_text(GeasContract* c, const GeasValue* value, GeasValue* out) {
    if (!c || !out) return GEAS_ERR_TYPE;
    return toC(bytesText(c, value, *out));
}

GEAS_EXPORT GeasStatus geas_bytes_list(GeasContract* c, const GeasValue* value, GeasValue* out) {
    if (!c || !out) return GEAS_ERR_TYPE;
    return toC(bytesList(c, value, *out));
}

GEAS_EXPORT GeasStatus geas_list_new(GeasContract* c, uint32_t elem_ty, uint64_t cap,
                                     GeasValue* out) {
    if (!c || !out) return GEAS_ERR_TYPE;
    return toC(listNew(c, elem_ty, cap, *out));
}

GEAS_EXPORT GeasStatus geas_list_push(GeasContract* c, GeasValue* list, const GeasValue* elem) {
    if (!c || !list || !elem) return GEAS_ERR_TYPE;
    return toC(listPush(c, *list, *elem));
}

GEAS_EXPORT const GeasValue* geas_list_get(const GeasValue* v, uint64_t idx) {
    if (!v) return nullptr;
    return listGet(*v, idx);
}

GEAS_EXPORT GeasStatus geas_list_set(GeasValue* list, uint64_t idx, const GeasValue* elem) {
    if (!list || !elem) return GEAS_ERR_TYPE;
    return toC(listSet(*list, idx, *elem));
}

GEAS_EXPORT GeasValue geas_map_new(GeasContract*, uint32_t key_ty) {
    return mapNew(key_ty);
}

GEAS_EXPORT GeasStatus geas_map_new_into(GeasContract* c, uint32_t key_ty, GeasValue* out) {
    if (!c || !out) return GEAS_ERR_TYPE;
    *out = mapNew(key_ty);
    return GEAS_OK;
}

GEAS_EXPORT GeasStatus geas_map_set(GeasContract* c, GeasValue* m, const GeasValue* k,
                                    const GeasValue* v) {
    if (!c || !m || !k || !v) return GEAS_ERR_TYPE;
    return toC(mapSet(c, *m, *k, *v));
}

GEAS_EXPORT int geas_map_get(const GeasValue* m, const GeasValue* k, const GeasValue** out) {
    if (!m || !k || !out) return 0;
    return mapGet(*m, *k, out) ? 1 : 0;
}

GEAS_EXPORT GeasStatus geas_tuple_new(GeasContract* c, uint64_t count, GeasValue* out) {
    if (!c || !out) return GEAS_ERR_TYPE;
    return toC(tupleNew(c, count, *out));
}

GEAS_EXPORT GeasStatus geas_value_deep_copy(GeasContract* c, const GeasValue* src, GeasValue* dst) {
    if (!c || !src || !dst) return GEAS_ERR_TYPE;
    return toC(deepCopy(c, *src, *dst));
}

GEAS_EXPORT int geas_value_eq(const GeasValue* a, const GeasValue* b) {
    return valueEq(a, b) ? 1 : 0;
}

GEAS_EXPORT GeasStatus geas_value_render(const GeasValue* v, char* buf, size_t cap, size_t* need) {
    if (!v || !need) return GEAS_ERR_TYPE;
    return toC(valueRender(*v, buf, cap, need));
}
