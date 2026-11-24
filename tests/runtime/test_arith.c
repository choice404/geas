/* test_arith.c: the arithmetic fault gate. It loads tests/runtime/arith.geas
 * and runs every operation the language checks at both sides of its bound:
 * Int, UInt, and Byte + - * / %, unary minus, Duration and Time arithmetic,
 * size and least literals as operands, list reads and writes, Bytes reads,
 * and map reads. A case outside the range answers GEAS_ERR_TYPE from the
 * thunk with no latch moved, the case just inside answers its value, and a
 * Float division by zero answers IEEE's infinity or NaN instead of a fault.
 * ArithCourse halts with GEAS_ERR_TYPE when its own body faults and when a
 * pledge it calls faults, and finishes when neither does. ArithRemedy's
 * remedy faults, is recorded failed with GEAS_ERR_TYPE, and the pass runs
 * the next remedy and ends Broken. Runs under ASan, LSan, and UBSan, so a
 * check spelled as C arithmetic that wraps would be reported too. */

#include <geas/geas.h>

#include <math.h>
#include <stdio.h>
#include <string.h>

#define ARITH_SO "target/geas-out/libarith.geas.so"

/* Real time a course gets before the gate calls it lost */
#define COURSE_WAIT_MS 5000

static int g_fail = 0;
static int g_cases = 0;

#define CHECK(cond, what)                                      \
    do {                                                       \
        if (!(cond)) {                                         \
            fprintf(stderr, "[test_arith] FAIL: %s\n", what);  \
            g_fail = 1;                                        \
        }                                                      \
    } while (0)

static GeasValue scalar_of(uint32_t ty) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = ty;
    return v;
}

static GeasValue int_val(int64_t i) {
    GeasValue v = scalar_of(GEAS_TY_INT);
    v.as.i = i;
    return v;
}

static GeasValue uint_val(uint64_t u) {
    GeasValue v = scalar_of(GEAS_TY_UINT);
    v.as.u = u;
    return v;
}

static GeasValue byte_val(uint8_t b) {
    GeasValue v = scalar_of(GEAS_TY_BYTE);
    v.as.b = b;
    return v;
}

static GeasValue float_val(double f) {
    GeasValue v = scalar_of(GEAS_TY_FLOAT);
    v.as.f = f;
    return v;
}

static GeasValue text_val(uint32_t ty, const char* s, uint64_t len) {
    GeasValue v = scalar_of(ty);
    v.as.s.ptr = (uint8_t*)s;
    v.as.s.len = len;
    return v;
}

/* A host built list or map over the caller's slots, deep copied at fulfill */
static GeasValue list_of(uint32_t ty, GeasValue* slots, uint64_t n, uint32_t elem) {
    GeasValue v = scalar_of(ty);
    v.as.list.data = slots;
    v.as.list.len = n;
    v.as.list.cap = n;
    v.as.list.elem_ty = elem;
    return v;
}

/* Whether two scalars of one tag hold the same value, NaN never equal */
static int same_scalar(const GeasValue* got, const GeasValue* want) {
    if (got->ty != want->ty) return 0;
    switch (want->ty) {
        case GEAS_TY_UINT: return got->as.u == want->as.u;
        case GEAS_TY_BYTE: return got->as.b == want->as.b;
        case GEAS_TY_FLOAT: return got->as.f == want->as.f;
        default: return got->as.i == want->as.i;
    }
}

/* The payload of a Some, NULL for anything else */
static const GeasValue* some_of(const GeasValue* v) {
    if (v->ty != GEAS_TY_OPTION || v->tag != 1 || !v->as.box) return NULL;
    return (const GeasValue*)v->as.box;
}

static GeasStatus run(GeasContract* c, const char* pledge, GeasValue* args, size_t n,
                      GeasValue* out) {
    memset(out, 0, sizeof(*out));
    g_cases++;
    return geas_pledge_fulfill_sync(c, pledge, args, n, NULL, 0, out);
}

/* One case inside the range: OK and Some around the wanted scalar */
static void expect_value(GeasContract* c, const char* pledge, GeasValue* args, size_t n,
                         GeasValue want, const char* what) {
    GeasValue out;
    GeasStatus st = run(c, pledge, args, n, &out);
    const GeasValue* got = some_of(&out);
    if (st != GEAS_OK || !got || !same_scalar(got, &want)) {
        fprintf(stderr, "[test_arith] FAIL: %s answered status %d\n", what, (int)st);
        g_fail = 1;
    }
}

/* One case outside the range: GEAS_ERR_TYPE from the thunk */
static void expect_fault(GeasContract* c, const char* pledge, GeasValue* args, size_t n,
                         const char* what) {
    GeasValue out;
    GeasStatus st = run(c, pledge, args, n, &out);
    if (st != GEAS_ERR_TYPE) {
        fprintf(stderr, "[test_arith] FAIL: %s answered status %d, not GEAS_ERR_TYPE\n",
                what, (int)st);
        g_fail = 1;
    }
}

/* Two operand helpers, the fault case and the case just inside */
static void pair_fault(GeasContract* c, const char* pledge, GeasValue a, GeasValue b,
                       const char* what) {
    GeasValue args[2] = { a, b };
    expect_fault(c, pledge, args, 2, what);
}

static void pair_value(GeasContract* c, const char* pledge, GeasValue a, GeasValue b,
                       GeasValue want, const char* what) {
    GeasValue args[2] = { a, b };
    expect_value(c, pledge, args, 2, want, what);
}

static void one_fault(GeasContract* c, const char* pledge, GeasValue a, const char* what) {
    expect_fault(c, pledge, &a, 1, what);
}

static void one_value(GeasContract* c, const char* pledge, GeasValue a, GeasValue want,
                      const char* what) {
    expect_value(c, pledge, &a, 1, want, what);
}

static void int_cases(GeasContract* c) {
    pair_fault(c, "int_add", int_val(INT64_MAX), int_val(1), "Int max + 1");
    pair_value(c, "int_add", int_val(INT64_MAX), int_val(0), int_val(INT64_MAX), "Int max + 0");
    pair_fault(c, "int_add", int_val(INT64_MIN), int_val(-1), "Int min + -1");
    pair_value(c, "int_add", int_val(INT64_MIN + 1), int_val(-1), int_val(INT64_MIN),
               "Int min + 1 + -1");
    pair_fault(c, "int_sub", int_val(INT64_MIN), int_val(1), "Int min - 1");
    pair_value(c, "int_sub", int_val(INT64_MIN + 1), int_val(1), int_val(INT64_MIN),
               "Int min + 1 - 1");
    pair_fault(c, "int_sub", int_val(INT64_MAX), int_val(-1), "Int max - -1");
    pair_value(c, "int_sub", int_val(INT64_MAX - 1), int_val(-1), int_val(INT64_MAX),
               "Int max - 1 - -1");
    pair_fault(c, "int_mul", int_val(INT64_MAX / 2 + 1), int_val(2), "Int (max / 2 + 1) * 2");
    pair_value(c, "int_mul", int_val(INT64_MAX / 2), int_val(2), int_val(INT64_MAX - 1),
               "Int (max / 2) * 2");
    pair_fault(c, "int_mul", int_val(INT64_MIN / 2 - 1), int_val(2), "Int (min / 2 - 1) * 2");
    pair_value(c, "int_mul", int_val(INT64_MIN / 2), int_val(2), int_val(INT64_MIN),
               "Int (min / 2) * 2");
    pair_fault(c, "int_mul", int_val(INT64_MIN), int_val(-1), "Int min * -1");
    pair_value(c, "int_mul", int_val(INT64_MIN + 1), int_val(-1), int_val(INT64_MAX),
               "Int (min + 1) * -1");
}

static void int_division_cases(GeasContract* c) {
    pair_fault(c, "int_div", int_val(7), int_val(0), "Int 7 / 0");
    pair_value(c, "int_div", int_val(7), int_val(1), int_val(7), "Int 7 / 1");
    pair_fault(c, "int_rem", int_val(7), int_val(0), "Int 7 % 0");
    pair_value(c, "int_rem", int_val(7), int_val(1), int_val(0), "Int 7 % 1");
    pair_fault(c, "int_div", int_val(INT64_MIN), int_val(-1), "Int min / -1");
    pair_value(c, "int_div", int_val(INT64_MIN + 1), int_val(-1), int_val(INT64_MAX),
               "Int (min + 1) / -1");
    pair_value(c, "int_div", int_val(INT64_MIN), int_val(1), int_val(INT64_MIN), "Int min / 1");
    pair_fault(c, "int_rem", int_val(INT64_MIN), int_val(-1), "Int min % -1");
    pair_value(c, "int_rem", int_val(INT64_MIN + 1), int_val(-1), int_val(0),
               "Int (min + 1) % -1");
    pair_value(c, "int_rem", int_val(INT64_MIN), int_val(-2), int_val(0), "Int min % -2");
    one_fault(c, "int_neg", int_val(INT64_MIN), "unary minus on Int min");
    one_value(c, "int_neg", int_val(INT64_MIN + 1), int_val(INT64_MAX),
              "unary minus on Int min + 1");
    one_value(c, "int_neg", int_val(INT64_MAX), int_val(INT64_MIN + 1), "unary minus on Int max");
}

static void uint_cases(GeasContract* c) {
    pair_fault(c, "uint_add", uint_val(UINT64_MAX), uint_val(1), "UInt max + 1");
    pair_value(c, "uint_add", uint_val(UINT64_MAX - 1), uint_val(1), uint_val(UINT64_MAX),
               "UInt max - 1 + 1");
    pair_fault(c, "uint_sub", uint_val(0), uint_val(1), "UInt 0 - 1");
    pair_value(c, "uint_sub", uint_val(1), uint_val(1), uint_val(0), "UInt 1 - 1");
    pair_fault(c, "uint_mul", uint_val(UINT64_MAX / 2 + 1), uint_val(2),
               "UInt (max / 2 + 1) * 2");
    pair_value(c, "uint_mul", uint_val(UINT64_MAX / 2), uint_val(2), uint_val(UINT64_MAX - 1),
               "UInt (max / 2) * 2");
    pair_fault(c, "uint_div", uint_val(7), uint_val(0), "UInt 7 / 0");
    pair_value(c, "uint_div", uint_val(UINT64_MAX), uint_val(1), uint_val(UINT64_MAX),
               "UInt max / 1");
    pair_fault(c, "uint_rem", uint_val(7), uint_val(0), "UInt 7 % 0");
    pair_value(c, "uint_rem", uint_val(UINT64_MAX), uint_val(UINT64_MAX), uint_val(0),
               "UInt max % max");
}

static void byte_cases(GeasContract* c) {
    pair_fault(c, "byte_add", byte_val(255), byte_val(1), "Byte 255 + 1");
    pair_value(c, "byte_add", byte_val(254), byte_val(1), byte_val(255), "Byte 254 + 1");
    pair_fault(c, "byte_sub", byte_val(0), byte_val(1), "Byte 0 - 1");
    pair_value(c, "byte_sub", byte_val(1), byte_val(1), byte_val(0), "Byte 1 - 1");
    pair_fault(c, "byte_mul", byte_val(16), byte_val(16), "Byte 16 * 16");
    pair_value(c, "byte_mul", byte_val(15), byte_val(17), byte_val(255), "Byte 15 * 17");
    pair_fault(c, "byte_div", byte_val(7), byte_val(0), "Byte 7 / 0");
    pair_value(c, "byte_div", byte_val(255), byte_val(1), byte_val(255), "Byte 255 / 1");
    pair_fault(c, "byte_rem", byte_val(7), byte_val(0), "Byte 7 % 0");
    pair_value(c, "byte_rem", byte_val(255), byte_val(16), byte_val(15), "Byte 255 % 16");
}

/* Duration and Time cross as Int milliseconds */
static void span_cases(GeasContract* c) {
    pair_fault(c, "span_add", int_val(INT64_MAX), int_val(1), "Duration max + 1ms");
    pair_value(c, "span_add", int_val(INT64_MAX - 1), int_val(1), int_val(INT64_MAX),
               "Duration max - 1ms + 1ms");
    pair_fault(c, "span_sub", int_val(INT64_MIN), int_val(1), "Duration min - 1ms");
    pair_value(c, "span_sub", int_val(INT64_MIN + 1), int_val(1), int_val(INT64_MIN),
               "Duration min + 1ms - 1ms");
    pair_fault(c, "span_scale", int_val(INT64_MAX / 2 + 1), int_val(2), "Duration scaled past max");
    pair_value(c, "span_scale", int_val(INT64_MAX / 2), int_val(2), int_val(INT64_MAX - 1),
               "Duration scaled to max - 1ms");
    pair_fault(c, "span_scale", int_val(INT64_MIN), int_val(-1), "Duration min * -1");
    one_fault(c, "span_neg", int_val(INT64_MIN), "unary minus on Duration min");
    one_value(c, "span_neg", int_val(INT64_MIN + 1), int_val(INT64_MAX),
              "unary minus on Duration min + 1ms");
    pair_fault(c, "time_shift", int_val(INT64_MAX), int_val(1), "Time max + 1ms");
    pair_value(c, "time_shift", int_val(INT64_MAX - 1), int_val(1), int_val(INT64_MAX),
               "Time max - 1ms + 1ms");
    pair_fault(c, "time_back", int_val(INT64_MIN), int_val(1), "Time min - 1ms");
    pair_value(c, "time_back", int_val(INT64_MIN + 1), int_val(1), int_val(INT64_MIN),
               "Time min + 1ms - 1ms");
    pair_fault(c, "time_span", int_val(INT64_MAX), int_val(-1), "Time max - Time -1");
    pair_value(c, "time_span", int_val(INT64_MAX), int_val(0), int_val(INT64_MAX),
               "Time max - Time 0");
    pair_fault(c, "time_span", int_val(INT64_MIN), int_val(1), "Time min - Time 1");
    pair_value(c, "time_span", int_val(INT64_MIN), int_val(0), int_val(INT64_MIN),
               "Time min - Time 0");
}

/* 8T is 8 times 1024 to the fourth power, and -8388608T the least Int */
static void literal_cases(GeasContract* c) {
    const int64_t eight_tib = 8796093022208LL;
    one_fault(c, "size_add", int_val(INT64_MAX - eight_tib + 1), "size literal past Int max");
    one_value(c, "size_add", int_val(INT64_MAX - eight_tib), int_val(INT64_MAX),
              "size literal up to Int max");
    one_fault(c, "least_size_div", int_val(-1), "least size / -1");
    one_fault(c, "least_size_div", int_val(0), "least size / 0");
    one_value(c, "least_size_div", int_val(1), int_val(INT64_MIN), "least size / 1");
    one_fault(c, "least_int_add", int_val(-1), "least Int literal + -1");
    one_value(c, "least_int_add", int_val(0), int_val(INT64_MIN), "least Int literal + 0");
    one_value(c, "least_int_add", int_val(INT64_MAX), int_val(-1), "least Int literal + max");
    one_fault(c, "greatest_int_add", int_val(1), "greatest Int literal + 1");
    one_value(c, "greatest_int_add", int_val(0), int_val(INT64_MAX), "greatest Int literal + 0");
    one_fault(c, "least_span_add", int_val(-1), "least Duration literal + -1ms");
    one_value(c, "least_span_add", int_val(0), int_val(INT64_MIN), "least Duration literal + 0ms");
}

static void index_call(GeasContract* c, const char* pledge, int64_t at, int isFault,
                       int64_t want, const char* what) {
    GeasValue slots[3] = { int_val(1), int_val(2), int_val(3) };
    GeasValue args[2] = { list_of(GEAS_TY_LIST, slots, 3, GEAS_TY_INT), int_val(at) };
    if (isFault) {
        expect_fault(c, pledge, args, 2, what);
        return;
    }
    expect_value(c, pledge, args, 2, int_val(want), what);
}

static void bytes_call(GeasContract* c, int64_t at, int isFault, uint8_t want,
                       const char* what) {
    GeasValue args[2] = { text_val(GEAS_TY_BYTES, "a\xff\0", 3), int_val(at) };
    if (isFault) {
        expect_fault(c, "bytes_read", args, 2, what);
        return;
    }
    expect_value(c, "bytes_read", args, 2, byte_val(want), what);
}

static void index_cases(GeasContract* c) {
    index_call(c, "list_read", -1, 1, 0, "list read at -1");
    index_call(c, "list_read", 3, 1, 0, "list read at its length");
    index_call(c, "list_read", INT64_MIN, 1, 0, "list read at Int min");
    index_call(c, "list_read", 0, 0, 1, "list read at 0");
    index_call(c, "list_read", 2, 0, 3, "list read at its last index");
    index_call(c, "list_write", -1, 1, 0, "list write at -1");
    index_call(c, "list_write", 3, 1, 0, "list write at its length");
    index_call(c, "list_write", 2, 0, 7, "list write at its last index");
    bytes_call(c, -1, 1, 0, "Bytes read at -1");
    bytes_call(c, 3, 1, 0, "Bytes read at its length");
    bytes_call(c, 1, 0, 0xff, "Bytes read at 1");
    bytes_call(c, 2, 0, 0, "Bytes read at its last index");
}

/* A map read never faults: Some around the value on a hit, None on a miss */
static void map_cases(GeasContract* c) {
    GeasValue pairs[2] = { text_val(GEAS_TY_STRING, "k", 1), int_val(41) };
    GeasValue hit[2] = { list_of(GEAS_TY_MAP, pairs, 2, GEAS_TY_STRING),
                         text_val(GEAS_TY_STRING, "k", 1) };
    GeasValue out;
    CHECK(run(c, "map_read", hit, 2, &out) == GEAS_OK, "map read of a present key runs");
    const GeasValue* found = some_of(&out);
    const GeasValue* inner = found ? some_of(found) : NULL;
    CHECK(inner && inner->ty == GEAS_TY_INT && inner->as.i == 41,
          "map read of a present key is Some(41)");
    GeasValue miss[2] = { hit[0], text_val(GEAS_TY_STRING, "absent", 6) };
    CHECK(run(c, "map_read", miss, 2, &out) == GEAS_OK, "map read of a missing key runs");
    found = some_of(&out);
    CHECK(found && found->ty == GEAS_TY_OPTION && found->tag == 0,
          "map read of a missing key is None, not a fault");
}

/* The Float answer behind one call, NaN when the call did not answer one */
static double float_answer(GeasContract* c, const char* pledge, double a, double b) {
    GeasValue args[2] = { float_val(a), float_val(b) };
    GeasValue out;
    if (run(c, pledge, args, 2, &out) != GEAS_OK) return NAN;
    const GeasValue* got = some_of(&out);
    if (!got || got->ty != GEAS_TY_FLOAT) return NAN;
    return got->as.f;
}

/* Float follows IEEE: no fault, an infinity or a NaN */
static void float_cases(GeasContract* c) {
    double up = float_answer(c, "float_div", 1.0, 0.0);
    CHECK(isinf(up) && up > 0, "Float 1.0 / 0.0 is positive infinity");
    double down = float_answer(c, "float_div", -1.0, 0.0);
    CHECK(isinf(down) && down < 0, "Float -1.0 / 0.0 is negative infinity");
    double negzero = float_answer(c, "float_div", 1.0, -0.0);
    CHECK(isinf(negzero) && negzero < 0, "Float 1.0 / -0.0 is negative infinity");
    GeasValue args[2] = { float_val(0.0), float_val(0.0) };
    GeasValue out;
    CHECK(run(c, "float_div", args, 2, &out) == GEAS_OK, "Float 0.0 / 0.0 runs");
    const GeasValue* got = some_of(&out);
    CHECK(got && got->ty == GEAS_TY_FLOAT && isnan(got->as.f), "Float 0.0 / 0.0 is NaN");
    double past = float_answer(c, "float_mul", 1.0e308, 10.0);
    CHECK(isinf(past) && past > 0, "Float past its largest is infinity");
    double inside = float_answer(c, "float_mul", 1.0e307, 10.0);
    CHECK(inside == 1.0e308, "Float up to its largest stays finite");
}

/* Whether the named item reads in the given partial state */
static int item_is(GeasContract* c, GeasItemState k, const char* name) {
    size_t n = geas_partial_count(c, k);
    for (size_t i = 0; i < n; i++) {
        const char* item = geas_partial_name(c, k, i);
        if (item && strcmp(item, name) == 0) return 1;
    }
    return 0;
}

static void faults_contract(GeasRuntime* rt) {
    GeasContract* c = NULL;
    CHECK(geas_contract_sign(rt, "ArithFaults", NULL, 0, 0, &c) == GEAS_OK, "sign ArithFaults");
    if (!c) return;
    int_cases(c);
    int_division_cases(c);
    uint_cases(c);
    byte_cases(c);
    span_cases(c);
    literal_cases(c);
    index_cases(c);
    map_cases(c);
    float_cases(c);
    /* Every pledge faulted at least once and answered at least once, and
     * idle was never called, so the faults moved nothing the policy reads */
    CHECK(geas_contract_state(c) == GEAS_SIGNED, "ArithFaults stays Signed");
    CHECK(item_is(c, GEAS_ITEM_PENDING, "idle"), "idle stays pending");
    CHECK(geas_partial_count(c, GEAS_ITEM_BROKEN) == 0, "no fault latched a pledge broken");
    CHECK(geas_contract_break(c) == GEAS_OK, "break ArithFaults");
    geas_contract_free(c);
}

/* Signs ArithCourse on its base vow and waits for the course to settle */
static GeasContract* course_run(GeasRuntime* rt, int64_t base, GeasCourseInfo* info) {
    GeasVowBinding vow = { "base", int_val(base) };
    GeasContract* c = NULL;
    CHECK(geas_contract_sign(rt, "ArithCourse", &vow, 1, 0, &c) == GEAS_OK, "sign ArithCourse");
    if (!c) return NULL;
    memset(info, 0, sizeof(*info));
    info->size = sizeof(*info);
    CHECK(geas_course_wait(c, COURSE_WAIT_MS, info) == GEAS_OK, "course wait");
    return c;
}

/* The course's own body faults at seen + 1, and second's body at next * 2;
 * either halts the course with GEAS_ERR_TYPE, second never latching */
static void course_case(GeasRuntime* rt, int64_t base, int isFault, const char* what) {
    GeasCourseInfo info;
    GeasContract* c = course_run(rt, base, &info);
    if (!c) return;
    g_cases++;
    if (isFault) {
        CHECK(info.state == GEAS_COURSE_HALTED, what);
        CHECK(info.status == GEAS_ERR_TYPE, what);
        CHECK(item_is(c, GEAS_ITEM_PENDING, "second"), what);
    } else {
        CHECK(info.state == GEAS_COURSE_FINISHED, what);
        CHECK(item_is(c, GEAS_ITEM_FULFILLED, "second"), what);
    }
    CHECK(item_is(c, GEAS_ITEM_FULFILLED, "first"), what);
    CHECK(geas_contract_break(c) == GEAS_OK, "break ArithCourse");
    geas_contract_free(c);
}

static void course_contract(GeasRuntime* rt) {
    course_case(rt, INT64_MAX, 1, "a fault in the course body halts it with GEAS_ERR_TYPE");
    course_case(rt, INT64_MAX - 1, 1, "a fault in a called pledge halts the course");
    course_case(rt, INT64_MAX / 2 - 1, 0, "the course just inside both bounds finishes");
}

/* undo_take faults on amount + 1 for Int max, is recorded failed with
 * GEAS_ERR_TYPE, and undo_keep still runs after it */
static void remedy_case(GeasRuntime* rt, int64_t amount, int isFault, const char* what) {
    GeasContract* c = NULL;
    CHECK(geas_contract_sign(rt, "ArithRemedy", NULL, 0, 0, &c) == GEAS_OK, "sign ArithRemedy");
    if (!c) return;
    g_cases++;
    GeasValue out;
    GeasValue kept = int_val(5);
    CHECK(run(c, "keep", &kept, 1, &out) == GEAS_OK, "keep runs");
    GeasValue taken = int_val(amount);
    CHECK(run(c, "take", &taken, 1, &out) == GEAS_OK, "take runs");
    CHECK(geas_contract_break(c) == GEAS_OK, "break ArithRemedy");
    CHECK(geas_contract_state(c) == GEAS_BROKEN, what);
    CHECK(geas_remedy_state(c, "undo_keep") == GEAS_REMEDY_DONE, what);
    if (isFault) {
        CHECK(geas_remedy_state(c, "undo_take") == GEAS_REMEDY_FAILED, what);
        CHECK(geas_partial_remedy_count(c) == 1, what);
        const char* name = geas_partial_remedy_name(c, 0);
        CHECK(name && strcmp(name, "undo_take") == 0, what);
        CHECK(geas_partial_remedy_status(c, 0) == GEAS_ERR_TYPE, what);
    } else {
        CHECK(geas_remedy_state(c, "undo_take") == GEAS_REMEDY_DONE, what);
        CHECK(geas_partial_remedy_count(c) == 0, what);
    }
    geas_contract_free(c);
}

static void remedy_contract(GeasRuntime* rt) {
    remedy_case(rt, INT64_MAX, 1, "a fault in a remedy body records it failed with GEAS_ERR_TYPE");
    remedy_case(rt, INT64_MAX - 1, 0, "the remedy just inside its bound is done");
}

int main(void) {
    GeasRuntime* rt = NULL;
    if (geas_runtime_init(NULL, &rt) != GEAS_OK) {
        fprintf(stderr, "[test_arith] FAIL: runtime init\n");
        return 1;
    }
    CHECK(geas_module_load(rt, ARITH_SO) == GEAS_OK, "module load");
    faults_contract(rt);
    course_contract(rt);
    remedy_contract(rt);
    geas_runtime_shutdown(rt);
    if (g_fail) return 1;
    printf("[test_arith] ok (%d cases)\n", g_cases);
    return 0;
}
