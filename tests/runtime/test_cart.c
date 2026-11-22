/* test_cart.c: composite vows end to end. skeleton/cart.geas is built by
 * the compiler into a module whose two contracts sign on a Basket, a record
 * holding a list of line records, an optional coupon, and a map of tags,
 * beside a sum, a tuple, and a list of strings. This host signs on the
 * declared defaults and on a basket it builds in its own memory, changes and
 * drops its buffers after the sign to prove the instance kept its own deep
 * copy, reads every vow back through geas_vow_ref, and drives the pledges
 * that read the basket in place and build changed copies of it.
 *
 * Every malformed override, a list of the wrong element tag, a record a
 * field short, a String that is not UTF-8 three levels down, an Option tag
 * with no box, a map with a key twice, a sum tag past its variants, a tuple
 * a slot long, answers GEAS_ERR_TYPE with no instance. A parked Cart resumes
 * and is claimed in fresh runtimes with its vows intact, a row whose basket
 * was edited in the store answers GEAS_ERR_TYPE and stays put, and a fuzz
 * of the vows column answers a named status every round. The engine driven
 * Checkout parks in the middle of its wait, carrying the changed basket in
 * its frame and the signed one in its vows, and finishes in another
 * runtime. The last part hammers one instance and several from many
 * threads, which the TSan build of this gate runs. */

#ifndef TEST_NAME
#define TEST_NAME "test_cart"
#endif
#include "cart_util.h"

/* The names geas emit-header spells for skeleton/cart.geas, so the shape
 * hash a sign pins follows the module it loads */
#include "cart.geas.h"

#include <sqlite3.h>

#define CART_SO "target/geas-out/libcart.geas.so"
#define CART_V2_SO "target/geas-out/libcart_v2.geas.so"

/* Real time a test waits on a course before calling it lost */
#define WAIT_MS 5000

/* The rounds the vows column fuzz runs, GEAS_FUZZ_ROUNDS overriding */
#define DEFAULT_FUZZ_ROUNDS 200

/* The threads and the calls each makes in the hammer */
#define HAMMER_THREADS 8
#define HAMMER_CALLS 40

/* What the default Cart basket renders as */
#define DEFAULT_BASKET "{\"guest\", [{\"tea\", 2}], None, {}}"

/* ---- the host bodies Checkout calls ---- */

static pthread_mutex_t g_seen_mu = PTHREAD_MUTEX_INITIALIZER;
static char            g_priced[512];
static char            g_confirmed[512];
static atomic_int      g_confirms;

/* price(b) answers Ok(Line { sku: "gift", qty: 1 }) and keeps what it saw */
static GeasStatus fn_price(void* ctx, const GeasValue* args, size_t n, GeasValue* out) {
    if (n != 1) return GEAS_ERR_TYPE;
    pthread_mutex_lock(&g_seen_mu);
    render(&args[0], g_priced, sizeof(g_priced));
    pthread_mutex_unlock(&g_seen_mu);
    GeasValue fields[2];
    GeasValue line = line_into(fields, "gift", 1);
    return result_of(ctx, 0, &line, out);
}

/* confirm(b) answers Ok(Receipt { id: "R-1", lines: len }) and keeps b */
static GeasStatus fn_confirm(void* ctx, const GeasValue* args, size_t n, GeasValue* out) {
    if (n != 1 || args[0].ty != GEAS_TY_RECORD) return GEAS_ERR_TYPE;
    pthread_mutex_lock(&g_seen_mu);
    render(&args[0], g_confirmed, sizeof(g_confirmed));
    pthread_mutex_unlock(&g_seen_mu);
    atomic_fetch_add(&g_confirms, 1);
    const GeasValue* lines = &((const GeasValue*)args[0].as.list.data)[1];
    GeasValue fields[2] = { str_val("R-1"), int_val((int64_t)lines->as.list.len) };
    GeasValue receipt = arm_of(GEAS_TY_RECORD, 0, fields, 2, 0);
    return result_of(ctx, 0, &receipt, out);
}

static GeasRuntime* cart_runtime(void) {
    GeasRuntime* rt = fake_runtime();
    if (!rt) return NULL;
    int ok = geas_module_load(rt, CART_SO) == GEAS_OK &&
             geas_pledge_bind(rt, "Checkout.price", fn_price) == GEAS_OK &&
             geas_pledge_bind(rt, "Checkout.confirm", fn_confirm) == GEAS_OK;
    CHECK(ok, "load the cart module and bind Checkout");
    if (!ok) {
        geas_runtime_shutdown(rt);
        return NULL;
    }
    return rt;
}

/* ---- signing ---- */

/* The sku list every Cart needs, since its vow has no default */
static GeasVowBinding skus_binding(GeasValue* slots) {
    const char* const items[] = { "tea", "jam" };
    GeasVowBinding b = { "skus", strings_into(slots, items, 2) };
    return b;
}

static GeasContract* sign_cart(GeasRuntime* rt, const GeasVowBinding* vows, size_t n) {
    GeasContract* c = NULL;
    GeasStatus st = geas_contract_sign(rt, "Cart", vows, n, 0, &c);
    CHECK(st == GEAS_OK && c, "sign Cart");
    return st == GEAS_OK ? c : NULL;
}

/* One fulfillment, its answer rendered against want */
static void expect_call(GeasContract* c, const char* pledge, const GeasValue* args, size_t n,
                        const char* want) {
    GeasValue out;
    GeasStatus st = geas_pledge_fulfill_sync(c, pledge, args, n, NULL, 0, &out);
    CHECK(st == GEAS_OK, pledge);
    if (st == GEAS_OK) CHECK(renders_as(&out, want), pledge);
}

/* The declared defaults, every composite vow read back whole */
static void test_defaults(void) {
    GeasRuntime* rt = cart_runtime();
    if (!rt) return;
    GeasValue slots[2];
    GeasVowBinding skus = skus_binding(slots);
    GeasContract* c = NULL;
    CHECK(geas_contract_sign(rt, "Cart", NULL, 0, 0, &c) == GEAS_ERR_UNBOUND && !c,
          "a composite vow with no default and no override refuses the sign");
    CHECK(geas_contract_sign(rt, "Cart", &skus, 1, GEAS_HASH_Cart ^ 1, &c) == GEAS_ERR_VERSION &&
              !c, "a wrong shape hash refuses the sign");
    CHECK(geas_contract_sign(rt, "Cart", &skus, 1, GEAS_HASH_Cart, &c) == GEAS_OK && c,
          "sign Cart pinned to the hash emit-header spells");
    if (c) {
        CHECK(renders_as(geas_vow_ref(c, "basket"), DEFAULT_BASKET), "the default basket");
        CHECK(renders_as(geas_vow_ref(c, "tier"), "#0"), "the default tier");
        CHECK(renders_as(geas_vow_ref(c, "window"), "(1, 99)"), "the default window");
        CHECK(renders_as(geas_vow_ref(c, "skus"), "[\"tea\", \"jam\"]"), "the sku override");
        GeasValue tag = str_val("tea");
        GeasValue sku = str_val("jam");
        expect_call(c, "count", NULL, 0, "Ok(2)");
        expect_call(c, "describe", &tag, 1, "Ok(\"tea/none\")");
        expect_call(c, "listed", &sku, 1, "Ok(true)");
        CHECK(geas_contract_break(c) == GEAS_OK, "break");
    }
    geas_runtime_shutdown(rt);
}

/* A host built basket: copied deep at sign, so the host's buffers change
 * and nothing the instance reads moves */
static void test_override(void) {
    GeasRuntime* rt = cart_runtime();
    if (!rt) return;
    HostBasket hb;
    const char* const skus[] = { "tea", "jam" };
    const int64_t qtys[] = { 2, 3 };
    const char* const tags[] = { "tea" };
    GeasValue points = int_val(4);
    GeasValue slots[2];
    GeasVowBinding vows[3] = {
        { "basket", *basket_into(&hb, "ada", skus, qtys, 2, "SAVE", tags, 1) },
        { "tier", arm_of(GEAS_TY_SUM, 1, &points, 1, 0) },
        skus_binding(slots),
    };
    GeasContract* c = sign_cart(rt, vows, 3);
    if (c) {
        const char* want = "{\"ada\", [{\"tea\", 2}, {\"jam\", 3}], Some(\"SAVE\"), {\"tea\": 1}}";
        hb.line_fields[0][1] = int_val(99);
        hb.coupon_box = str_val("GONE");
        memset(hb.tag_slots, 0, sizeof(hb.tag_slots));
        points = int_val(-1);
        CHECK(renders_as(geas_vow_ref(c, "basket"), want), "the basket is the instance's own copy");
        CHECK(renders_as(geas_vow_ref(c, "tier"), "#1(4)"), "the tier is the instance's own copy");
        GeasValue tag = str_val("tea");
        expect_call(c, "count", NULL, 0, "Ok(9)");
        expect_call(c, "describe", &tag, 1, "Ok(\"tea/SAVE/tea\")");
        CHECK(geas_contract_break(c) == GEAS_OK, "break");
    }
    geas_runtime_shutdown(rt);
}

/* Changed copies of the vow come back as answers and the vow stays put */
static void test_copies(void) {
    GeasRuntime* rt = cart_runtime();
    if (!rt) return;
    GeasValue slots[2];
    GeasVowBinding skus = skus_binding(slots);
    GeasContract* c = sign_cart(rt, &skus, 1);
    if (!c) {
        geas_runtime_shutdown(rt);
        return;
    }
    GeasValue add_args[2] = { str_val("tea"), int_val(3) };
    expect_call(c, "add", add_args, 2, "Ok({\"guest\", [{\"tea\", 5}], None, {\"tea\": 3}})");
    GeasValue zero[2] = { str_val("tea"), int_val(0) };
    expect_call(c, "add", zero, 2, "Err(#1(\"qty\"))");
    GeasValue code = str_val("C1");
    expect_call(c, "rewrite", &code, 1, "Ok({\"guest\", [{\"tea\", 3}], Some(\"C1\"), {}})");
    for (int i = 0; i < 200; i++) {
        GeasValue out;
        CHECK(geas_pledge_fulfill_sync(c, "add", add_args, 2, NULL, 0, &out) == GEAS_OK,
              "add again and again");
        CHECK(geas_pledge_fulfill_sync(c, "rewrite", &code, 1, NULL, 0, &out) == GEAS_OK,
              "rewrite again and again");
    }
    CHECK(renders_as(geas_vow_ref(c, "basket"), DEFAULT_BASKET), "the vow is untouched");
    CHECK(geas_contract_break(c) == GEAS_OK, "break");
    geas_runtime_shutdown(rt);
}

/* ---- the checked boundary on a composite vow ---- */

static void expect_refused(GeasRuntime* rt, GeasValue basket, const char* what) {
    GeasValue slots[2];
    GeasVowBinding vows[2] = { { "basket", basket }, skus_binding(slots) };
    GeasContract* c = NULL;
    GeasStatus st = geas_contract_sign(rt, "Cart", vows, 2, 0, &c);
    if (st != GEAS_ERR_TYPE) fprintf(stderr, "[%s]   %s: status %d\n", TEST_NAME, what, st);
    CHECK(st == GEAS_ERR_TYPE && !c, what);
}

static void test_refused(void) {
    GeasRuntime* rt = cart_runtime();
    if (!rt) return;
    const char* const skus[] = { "tea" };
    const int64_t qtys[] = { 2 };
    const char* const tags[] = { "a", "b" };
    HostBasket hb;
    GeasValue* b = basket_into(&hb, "ada", skus, qtys, 1, "SAVE", tags, 2);
    expect_refused(rt, arm_of(GEAS_TY_LIST, 0, hb.fields, 4, GEAS_TY_STRING), "a basket as a list");
    hb.fields[1].as.list.elem_ty = GEAS_TY_STRING;
    expect_refused(rt, *b, "lines of the wrong element tag");
    basket_into(&hb, "ada", skus, qtys, 1, "SAVE", tags, 2);
    hb.lines[0].as.list.len = 1;
    expect_refused(rt, *b, "a line a field short");
    basket_into(&hb, "ada", skus, qtys, 1, "SAVE", tags, 2);
    hb.line_fields[0][0].as.s.ptr = (uint8_t*)"\xff\xfe";
    hb.line_fields[0][0].as.s.len = 2;
    expect_refused(rt, *b, "a sku that is not UTF-8");
    basket_into(&hb, "ada", skus, qtys, 1, "SAVE", tags, 2);
    hb.fields[2].as.box = NULL;
    expect_refused(rt, *b, "a Some with no box");
    basket_into(&hb, "ada", skus, qtys, 1, "SAVE", tags, 2);
    hb.tag_slots[2] = str_val("a");
    expect_refused(rt, *b, "a tag map with a key twice");
    basket_into(&hb, "ada", skus, qtys, 1, "SAVE", tags, 2);
    hb.line_fields[0][1].ty = GEAS_TY_UINT;
    expect_refused(rt, *b, "a qty that is a UInt");
    basket_into(&hb, "ada", skus, qtys, 1, "SAVE", tags, 2);
    GeasValue slots[2];
    GeasValue wide[3] = { int_val(1), int_val(2), int_val(3) };
    GeasValue bad_tier = arm_of(GEAS_TY_SUM, 2, NULL, 0, 0);
    GeasVowBinding tier[3] = { { "basket", *b }, { "tier", bad_tier }, skus_binding(slots) };
    GeasContract* c = NULL;
    CHECK(geas_contract_sign(rt, "Cart", tier, 3, 0, &c) == GEAS_ERR_TYPE && !c,
          "a tier past its variants");
    GeasVowBinding window[3] = { { "basket", *b }, { "window", arm_of(GEAS_TY_TUPLE, 0, wide, 3, 0) },
                                 skus_binding(slots) };
    CHECK(geas_contract_sign(rt, "Cart", window, 3, 0, &c) == GEAS_ERR_TYPE && !c,
          "a window a slot long");
    GeasVowBinding good[2] = { { "basket", *b }, skus_binding(slots) };
    c = sign_cart(rt, good, 2);
    if (c) CHECK(geas_contract_break(c) == GEAS_OK, "the conforming basket signs");
    geas_runtime_shutdown(rt);
}

/* ---- park, resume, claim ---- */

/* Parks a Cart signed on a two line basket after add latched */
static void park_cart(const char* dsn, const char* key) {
    GeasRuntime* rt = cart_runtime();
    if (!rt) return;
    HostBasket hb;
    const char* const skus[] = { "tea", "jam" };
    const int64_t qtys[] = { 2, 3 };
    const char* const tags[] = { "tea" };
    GeasValue slots[2];
    GeasVowBinding vows[2] = { { "basket", *basket_into(&hb, "ada", skus, qtys, 2, "SAVE", tags, 1) },
                               skus_binding(slots) };
    GeasContract* c = sign_cart(rt, vows, 2);
    if (c) {
        GeasValue args[2] = { str_val("jam"), int_val(1) };
        GeasValue out;
        CHECK(geas_pledge_fulfill_sync(c, "add", args, 2, NULL, 0, &out) == GEAS_OK, "add");
        CHECK(geas_instance_park(c, dsn, key) == GEAS_OK, "park the cart");
        CHECK(geas_contract_break(c) == GEAS_OK, "break the parked cart");
    }
    geas_runtime_shutdown(rt);
}

#define PARKED_BASKET "{\"ada\", [{\"tea\", 2}, {\"jam\", 3}], Some(\"SAVE\"), {\"tea\": 1}}"

static void expect_parked(GeasContract* r) {
    CHECK(renders_as(geas_vow_ref(r, "basket"), PARKED_BASKET), "the basket came back");
    CHECK(renders_as(geas_vow_ref(r, "skus"), "[\"tea\", \"jam\"]"), "the skus came back");
    CHECK(geas_partial_count(r, GEAS_ITEM_FULFILLED) == 1, "add is still fulfilled");
    GeasValue tag = str_val("tea");
    expect_call(r, "describe", &tag, 1, "Ok(\"tea/SAVE/tea\")");
}

static void test_park(const char* dsn) {
    park_cart(dsn, "cart-a");
    GeasRuntime* rt = cart_runtime();
    if (!rt) return;
    GeasContract* r = NULL;
    CHECK(geas_instance_resume(rt, dsn, "cart-a", 0, &r) == GEAS_OK && r, "resume the cart");
    if (r) {
        expect_parked(r);
        CHECK(geas_contract_break(r) == GEAS_OK, "break the resumed");
    }
    geas_runtime_shutdown(rt);
    rt = cart_runtime();
    if (!rt) return;
    r = NULL;
    CHECK(geas_instance_claim(rt, dsn, "cart-a", 0, &r) == GEAS_OK && r, "claim the cart");
    if (r) {
        expect_parked(r);
        CHECK(geas_contract_break(r) == GEAS_OK, "break the claimed");
    }
    GeasContract* again = NULL;
    CHECK(geas_instance_resume(rt, dsn, "cart-a", 0, &again) != GEAS_OK && !again,
          "the claim took the row");
    geas_runtime_shutdown(rt);
}

/* ---- the amendment to version 2 ---- */

static GeasRuntime* cart_v2_runtime(void) {
    GeasRuntime* rt = fake_runtime();
    if (!rt) return NULL;
    if (geas_module_load(rt, CART_V2_SO) != GEAS_OK) {
        CHECK(0, "load the version 2 cart");
        geas_runtime_shutdown(rt);
        return NULL;
    }
    return rt;
}

/* The window retyped from a pair to a triple, coupons worked out of the
 * parked basket, skus renamed catalog, and the basket carried whole */
static void expect_amended(GeasContract* r) {
    CHECK(geas_contract_amended_from(r) == 1, "amended from version 1");
    CHECK(geas_partial_count(r, GEAS_ITEM_FULFILLED) == 1, "add kept its latch");
    CHECK(renders_as(geas_vow_ref(r, "basket"), PARKED_BASKET), "the basket carried");
    CHECK(renders_as(geas_vow_ref(r, "window"), "(1, 99, \"ada\")"), "the window retyped");
    CHECK(renders_as(geas_vow_ref(r, "coupons"), "[\"SAVE\"]"), "coupons worked out");
    CHECK(renders_as(geas_vow_ref(r, "catalog"), "[\"tea\", \"jam\"]"), "skus renamed catalog");
    CHECK(geas_vow_ref(r, "skus") == NULL, "no vow answers the old name");
    GeasValue sku = str_val("jam");
    expect_call(r, "listed", &sku, 1, "Ok(true)");
    expect_call(r, "coupon_count", NULL, 0, "Ok(1)");
}

static void test_amend(const char* dsn) {
    park_cart(dsn, "cart-v1");
    GeasRuntime* rt = cart_v2_runtime();
    if (!rt) return;
    GeasContract* r = NULL;
    CHECK(geas_instance_resume(rt, dsn, "cart-v1", 0, &r) == GEAS_OK && r,
          "resume the version 1 row as version 2");
    if (r) {
        expect_amended(r);
        CHECK(geas_instance_park(r, dsn, "cart-v1") == GEAS_OK, "park again as version 2");
        CHECK(geas_contract_break(r) == GEAS_OK, "break the amended");
    }
    geas_runtime_shutdown(rt);
    rt = cart_v2_runtime();
    if (!rt) return;
    r = NULL;
    CHECK(geas_instance_claim(rt, dsn, "cart-v1", 0, &r) == GEAS_OK && r,
          "claim the version 2 row");
    if (r) {
        CHECK(geas_contract_amended_from(r) == 0, "a version 2 row needs no amendment");
        CHECK(renders_as(geas_vow_ref(r, "window"), "(1, 99, \"ada\")"), "the window parked");
        CHECK(geas_contract_break(r) == GEAS_OK, "break the claimed");
    }
    geas_runtime_shutdown(rt);
}

/* ---- rows edited in the store ---- */

static int vows_get(sqlite3* db, const char* key, uint8_t** p, size_t* n) {
    sqlite3_stmt* s = NULL;
    *p = NULL;
    *n = 0;
    if (sqlite3_prepare_v2(db, "SELECT vows FROM geas_park WHERE pkey = ?1", -1, &s, NULL) !=
        SQLITE_OK) return 0;
    /* The store binds every string as a blob, the key among them */
    sqlite3_bind_blob(s, 1, key, (int)strlen(key), SQLITE_STATIC);
    if (sqlite3_step(s) == SQLITE_ROW) {
        *n = (size_t)sqlite3_column_bytes(s, 0);
        *p = malloc(*n + 1);
        if (*p && *n) memcpy(*p, sqlite3_column_blob(s, 0), *n);
    }
    sqlite3_finalize(s);
    return *p != NULL;
}

static int vows_set(sqlite3* db, const char* key, const uint8_t* p, size_t n) {
    sqlite3_stmt* s = NULL;
    if (sqlite3_prepare_v2(db, "UPDATE geas_park SET vows = ?1 WHERE pkey = ?2", -1, &s, NULL) !=
        SQLITE_OK) return 0;
    sqlite3_bind_blob(s, 1, n ? (const void*)p : (const void*)"", (int)n, SQLITE_TRANSIENT);
    sqlite3_bind_blob(s, 2, key, (int)strlen(key), SQLITE_STATIC);
    int ok = sqlite3_step(s) == SQLITE_DONE && sqlite3_changes(sqlite3_db_handle(s)) == 1;
    sqlite3_finalize(s);
    return ok;
}

/* Turns the bytes of the jam sku three levels down into invalid UTF-8 */
static int spoil_sku(uint8_t* p, size_t n) {
    for (size_t at = 0; at + 3 <= n; at++) {
        if (memcmp(p + at, "jam", 3) == 0) {
            p[at] = 0xff;
            return 1;
        }
    }
    return 0;
}

static void test_damaged(const char* dsn) {
    park_cart(dsn, "cart-bad");
    sqlite3* db = NULL;
    CHECK(sqlite3_open(dsn, &db) == SQLITE_OK, "open the park store");
    sqlite3_busy_timeout(db, 5000);
    uint8_t* blob = NULL;
    size_t n = 0;
    int ok = vows_get(db, "cart-bad", &blob, &n) && spoil_sku(blob, n) &&
             vows_set(db, "cart-bad", blob, n);
    CHECK(ok, "the sku inside the parked basket is spoiled");
    free(blob);
    sqlite3_close(db);
    GeasRuntime* rt = cart_runtime();
    if (!rt) return;
    GeasContract* r = NULL;
    CHECK(geas_instance_resume(rt, dsn, "cart-bad", 0, &r) == GEAS_ERR_TYPE && !r,
          "a resume refuses the spoiled basket");
    CHECK(geas_instance_claim(rt, dsn, "cart-bad", 0, &r) == GEAS_ERR_TYPE && !r,
          "a claim refuses the spoiled basket");
    CHECK(geas_instance_resume(rt, dsn, "cart-bad", 0, &r) == GEAS_ERR_TYPE && !r,
          "and the refused claim left the row in place");
    geas_runtime_shutdown(rt);
}

static uint64_t g_seed = 0x2545f4914f6cdd1dULL;

static uint64_t rnd(void) {
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 7;
    g_seed ^= g_seed << 17;
    return g_seed;
}

/* One to three edits of a copy: a bit flipped, a byte replaced, the blob
 * cut short */
static uint8_t* mutate(const uint8_t* from, size_t n, size_t* out_n) {
    uint8_t* p = malloc(n + 1);
    if (!p) return NULL;
    memcpy(p, from, n);
    size_t len = n;
    int edits = 1 + (int)(rnd() % 3);
    for (int i = 0; i < edits && len > 0; i++) {
        size_t at = (size_t)(rnd() % len);
        switch (rnd() % 3) {
            case 0: p[at] ^= (uint8_t)(1u << (rnd() % 8)); break;
            case 1: p[at] = (uint8_t)rnd(); break;
            default: len = at; break;
        }
    }
    *out_n = len;
    return p;
}

/* A resumed fuzz row is driven a little before it is broken */
static void exercise(GeasContract* c) {
    GeasValue tag = str_val("tea");
    GeasValue out;
    GeasStatus st = geas_pledge_fulfill_sync(c, "describe", &tag, 1, NULL, 0, &out);
    CHECK(status_named(st), "a resumed fuzz row answers describe with a status");
    char buf[256];
    render(geas_vow_ref(c, "basket"), buf, sizeof(buf));
    CHECK(geas_contract_break(c) == GEAS_OK, "break the resumed fuzz row");
}

static void test_fuzz(const char* dsn, int rounds) {
    park_cart(dsn, "cart-seed");
    sqlite3* db = NULL;
    CHECK(sqlite3_open(dsn, &db) == SQLITE_OK, "open the fuzz store");
    sqlite3_busy_timeout(db, 5000);
    uint8_t* seed = NULL;
    size_t n = 0;
    CHECK(vows_get(db, "cart-seed", &seed, &n) && n > 0, "read the seed vows");
    GeasRuntime* rt = cart_runtime();
    int resumed = 0;
    for (int round = 0; rt && seed && round < rounds; round++) {
        size_t len = 0;
        uint8_t* b = mutate(seed, n, &len);
        if (!b || !vows_set(db, "cart-seed", b, len)) {
            CHECK(0, "the fuzz row writes");
            free(b);
            break;
        }
        free(b);
        GeasContract* c = NULL;
        GeasStatus st = round % 2 ? geas_instance_claim(rt, dsn, "cart-seed", 0, &c)
                                  : geas_instance_resume(rt, dsn, "cart-seed", 0, &c);
        CHECK(status_named(st), "a mutated basket answers a status");
        if (st == GEAS_OK && c) {
            resumed++;
            exercise(c);
        }
        if (st == GEAS_OK && round % 2) park_cart(dsn, "cart-seed");
    }
    if (rt) geas_runtime_shutdown(rt);
    free(seed);
    sqlite3_close(db);
    fprintf(stderr, "[%s] vows fuzz: %d rounds, %d resumed\n", TEST_NAME, rounds, resumed);
}

/* ---- the engine driven Checkout ---- */

static uint32_t settle(GeasContract* c) {
    GeasCourseInfo info = { .size = sizeof(info) };
    CHECK(geas_course_wait(c, WAIT_MS, &info) == GEAS_OK, "the course wait answers");
    CHECK(info.state != GEAS_COURSE_RUNNING, "the course settles in time");
    return info.state;
}

static GeasContract* sign_checkout(GeasRuntime* rt) {
    HostBasket hb;
    const char* const skus[] = { "tea" };
    const int64_t qtys[] = { 2 };
    GeasVowBinding vow = { "basket", *basket_into(&hb, "ada", skus, qtys, 1, NULL, NULL, 0) };
    GeasContract* c = NULL;
    CHECK(geas_contract_sign(rt, "Checkout", &vow, 1, 0, &c) == GEAS_OK && c, "sign Checkout");
    return c;
}

#define CHECKOUT_BASKET "{\"ada\", [{\"tea\", 2}], None, {}}"
#define CONFIRMED "{\"ada\", [{\"tea\", 2}, {\"gift\", 1}], Some(\"WELCOME\"), {\"bo\": 2}}"

static void test_checkout(const char* dsn) {
    GeasRuntime* rt = cart_runtime();
    if (!rt) return;
    atomic_store(&g_confirms, 0);
    GeasContract* c = sign_checkout(rt);
    if (!c || settle(c) != GEAS_COURSE_WAITING) {
        CHECK(0, "the course waits on approved");
        geas_runtime_shutdown(rt);
        return;
    }
    CHECK(strcmp(g_priced, CHECKOUT_BASKET) == 0, "price saw the signed basket");
    CHECK(geas_instance_park(c, dsn, "checkout") == GEAS_OK, "park in the middle of the wait");
    CHECK(geas_contract_release(c) == GEAS_OK, "release the parked checkout");
    geas_runtime_shutdown(rt);

    rt = cart_runtime();
    if (!rt) return;
    GeasContract* r = NULL;
    CHECK(geas_instance_claim(rt, dsn, "checkout", 0, &r) == GEAS_OK && r, "claim the checkout");
    if (r) {
        CHECK(renders_as(geas_vow_ref(r, "basket"), CHECKOUT_BASKET), "the signed basket stayed");
        GeasValue by = str_val("bo");
        CHECK(geas_signal(r, "approved", &by, 1) == GEAS_OK, "approve");
        CHECK(settle(r) == GEAS_COURSE_FINISHED, "the course finishes");
        CHECK(atomic_load(&g_confirms) == 1, "confirm ran once");
        CHECK(strcmp(g_confirmed, CONFIRMED) == 0, "confirm saw the basket the course built");
        CHECK(geas_contract_state(r) == GEAS_FULFILLED, "the checkout is fulfilled");
        CHECK(geas_contract_break(r) == GEAS_OK, "break the finished checkout");
    }
    geas_runtime_shutdown(rt);
}

/* ---- many threads ---- */

typedef struct Hammer {
    GeasRuntime*  rt;
    GeasContract* c;
    int           failures;
} Hammer;

static void* hammer(void* arg) {
    Hammer* h = arg;
    GeasValue tag = str_val("tea");
    GeasValue add_args[2] = { str_val("tea"), int_val(1) };
    for (int i = 0; i < HAMMER_CALLS; i++) {
        GeasValue out;
        const GeasValue* b = geas_vow_ref(h->c, "basket");
        if (!b || b->ty != GEAS_TY_RECORD) h->failures++;
        if (geas_pledge_fulfill_sync(h->c, "describe", &tag, 1, NULL, 0, &out) != GEAS_OK)
            h->failures++;
        if (geas_pledge_fulfill_sync(h->c, "add", add_args, 2, NULL, 0, &out) != GEAS_OK)
            h->failures++;
    }
    return NULL;
}

/* Signs its own instance on a host basket, drives it, and breaks it */
static void* own_cart(void* arg) {
    Hammer* h = arg;
    GeasRuntime* rt = h->rt;
    for (int i = 0; i < HAMMER_CALLS / 4; i++) {
        HostBasket hb;
        const char* const skus[] = { "tea", "jam" };
        const int64_t qtys[] = { 1, 2 };
        GeasValue slots[2];
        GeasVowBinding vows[2] = { { "basket", *basket_into(&hb, "t", skus, qtys, 2, "X", NULL, 0) },
                                   skus_binding(slots) };
        GeasContract* c = NULL;
        if (geas_contract_sign(rt, "Cart", vows, 2, 0, &c) != GEAS_OK) {
            h->failures++;
            continue;
        }
        GeasValue out;
        if (geas_pledge_fulfill_sync(c, "count", NULL, 0, NULL, 0, &out) != GEAS_OK) h->failures++;
        if (geas_contract_break(c) != GEAS_OK) h->failures++;
    }
    return NULL;
}

static void run_threads(void* (*fn)(void*), Hammer* hs) {
    pthread_t threads[HAMMER_THREADS];
    for (int i = 0; i < HAMMER_THREADS; i++) pthread_create(&threads[i], NULL, fn, &hs[i]);
    for (int i = 0; i < HAMMER_THREADS; i++) pthread_join(threads[i], NULL);
}

static void test_threads(void) {
    GeasRuntime* rt = cart_runtime();
    if (!rt) return;
    GeasValue slots[2];
    GeasVowBinding skus = skus_binding(slots);
    GeasContract* c = sign_cart(rt, &skus, 1);
    Hammer hs[HAMMER_THREADS];
    for (int i = 0; c && i < HAMMER_THREADS; i++) hs[i] = (Hammer){ rt, c, 0 };
    if (c) run_threads(hammer, hs);
    for (int i = 0; c && i < HAMMER_THREADS; i++) CHECK(hs[i].failures == 0, "one instance, many threads");
    if (c) CHECK(renders_as(geas_vow_ref(c, "basket"), DEFAULT_BASKET), "the vow held still");
    if (c) CHECK(geas_contract_break(c) == GEAS_OK, "break the hammered cart");
    for (int i = 0; i < HAMMER_THREADS; i++) hs[i] = (Hammer){ rt, NULL, 0 };
    run_threads(own_cart, hs);
    for (int i = 0; i < HAMMER_THREADS; i++) CHECK(hs[i].failures == 0, "an instance per thread");
    geas_runtime_shutdown(rt);
}

static int fuzz_rounds(void) {
    const char* env = getenv("GEAS_FUZZ_ROUNDS");
    int n = env ? atoi(env) : DEFAULT_FUZZ_ROUNDS;
    return n > 0 ? n : DEFAULT_FUZZ_ROUNDS;
}

int main(void) {
    char dsn[64];
    if (!fresh_dsn(dsn, sizeof(dsn), "geas_cart")) {
        fprintf(stderr, "[%s] FAIL: mkstemp\n", TEST_NAME);
        return 1;
    }
    test_defaults();
    test_override();
    test_copies();
    test_refused();
    test_park(dsn);
    test_damaged(dsn);
    test_amend(dsn);
    test_checkout(dsn);
    test_threads();
    test_fuzz(dsn, fuzz_rounds());
    unlink(dsn);
    if (atomic_load(&g_failures)) return 1;
    printf("[%s] ok\n", TEST_NAME);
    return 0;
}
