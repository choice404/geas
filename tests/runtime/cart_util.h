/* cart_util.h: the value builders and readers the composite vow gates
 * share. A basket is built in host memory, slot arrays and boxes the test
 * owns, the way a host hands a composite vow to sign; the runtime deep
 * copies it, so the test can change or drop its buffers after the call. The
 * readers render a value in its canonical spelling, so a check compares a
 * whole basket in one line. Everything is static, each gate is one
 * translation unit and takes its own copy. */

#ifndef GEAS_TEST_CART_UTIL_H
#define GEAS_TEST_CART_UTIL_H

#include "workflow_util.h"

#include <unistd.h>

/* A value whose payload rides the list arm: a list, a map, a tuple, a
 * record, or a sum, over slots the caller owns */
UNUSED_OK static GeasValue arm_of(uint32_t ty, uint32_t tag, GeasValue* slots, uint64_t len,
                                  uint32_t elem_ty) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = ty;
    v.tag = tag;
    v.as.list.data = len ? slots : NULL;
    v.as.list.len = len;
    v.as.list.cap = len;
    v.as.list.elem_ty = elem_ty;
    return v;
}

/* An Option or a Result around a box the caller owns, NULL for None */
UNUSED_OK static GeasValue box_of(uint32_t ty, uint32_t tag, GeasValue* inner) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = ty;
    v.tag = tag;
    v.as.box = inner;
    return v;
}

/* The storage one host built basket lives in */
typedef struct HostBasket {
    GeasValue line_fields[4][2];
    GeasValue lines[4];
    GeasValue coupon_box;
    GeasValue tag_slots[8];
    GeasValue fields[4];
    GeasValue basket;
} HostBasket;

/* A line record over its two field slots */
UNUSED_OK static GeasValue line_into(GeasValue* fields, const char* sku, int64_t qty) {
    fields[0] = str_val(sku);
    fields[1] = int_val(qty);
    return arm_of(GEAS_TY_RECORD, 0, fields, 2, 0);
}

/* Basket { owner, lines, coupon, tags }: nlines lines named by skus with
 * qtys, a coupon when one is given, and ntags tags each weighing its index
 * plus one */
UNUSED_OK static GeasValue* basket_into(HostBasket* b, const char* owner, const char* const* skus,
                                        const int64_t* qtys, int nlines, const char* coupon,
                                        const char* const* tags, int ntags) {
    memset(b, 0, sizeof(*b));
    for (int i = 0; i < nlines; i++) b->lines[i] = line_into(b->line_fields[i], skus[i], qtys[i]);
    for (int i = 0; i < ntags; i++) {
        b->tag_slots[2 * i] = str_val(tags[i]);
        b->tag_slots[2 * i + 1] = int_val(i + 1);
    }
    b->coupon_box = coupon ? str_val(coupon) : int_val(0);
    b->fields[0] = str_val(owner);
    b->fields[1] = arm_of(GEAS_TY_LIST, 0, b->lines, (uint64_t)nlines, GEAS_TY_RECORD);
    b->fields[2] = box_of(GEAS_TY_OPTION, coupon ? 1 : 0, coupon ? &b->coupon_box : NULL);
    b->fields[3] = arm_of(GEAS_TY_MAP, 0, b->tag_slots, (uint64_t)ntags * 2, GEAS_TY_STRING);
    b->basket = arm_of(GEAS_TY_RECORD, 0, b->fields, 4, 0);
    return &b->basket;
}

/* A list of strings over slots the caller owns */
UNUSED_OK static GeasValue strings_into(GeasValue* slots, const char* const* items, int n) {
    for (int i = 0; i < n; i++) slots[i] = str_val(items[i]);
    return arm_of(GEAS_TY_LIST, 0, slots, (uint64_t)n, GEAS_TY_STRING);
}

/* The canonical spelling of a value, into a buffer the caller owns */
UNUSED_OK static const char* render(const GeasValue* v, char* buf, size_t cap) {
    size_t need = 0;
    if (!v || geas_value_render(v, buf, cap, &need) != GEAS_OK) snprintf(buf, cap, "<unrendered>");
    return buf;
}

/* Whether a value renders as want, reporting the two when it does not */
UNUSED_OK static int renders_as(const GeasValue* v, const char* want) {
    char buf[1024];
    render(v, buf, sizeof(buf));
    if (strcmp(buf, want) == 0) return 1;
    fprintf(stderr, "[%s]   rendered %s\n[%s]   wanted   %s\n", TEST_NAME, buf, TEST_NAME, want);
    return 0;
}

/* Whether a status is one the ABI names */
UNUSED_OK static int status_named(GeasStatus st) {
    return st >= GEAS_OK && st <= GEAS_ERR_STORE;
}

/* A fresh dsn for one run, so parallel runs of a gate never share a store */
UNUSED_OK static int fresh_dsn(char* dsn, size_t cap, const char* stem) {
    snprintf(dsn, cap, "/tmp/%s_XXXXXX", stem);
    int fd = mkstemp(dsn);
    if (fd < 0) return 0;
    close(fd);
    return 1;
}

#endif
