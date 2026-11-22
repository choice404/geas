/* test_store_rows.c: the SQLite park row held to its 1.0.0 bytes behind the
 * store backend seam. tests/store/park_rows.db is a park table written by
 * the 1.0.0 runtime: the engine driven saga resting on its delivered signal
 * under the key "course", and a Ledger with a committed transfer under the
 * key "ledger". This gate holds the SQLite backend to that file three ways.
 * The table the runtime creates in a fresh file is the same CREATE TABLE
 * text. The same instances parked today write the same bytes into every
 * column, the write's generation aside, which is a fresh odd number every
 * write. And the rows in a copy of the file resume, claim, and run to the
 * end on today's runtime, the course finishing fulfilled and the ledger
 * reading the balances it parked with.
 *
 * ./test_store_rows --emit DIR writes the fixture, which is only ever done by
 * the release whose row format it pins. */

#define TEST_NAME "test_store_rows"
#include "workflow_util.h"
#include "course_host.h"

#include "sqlite3.h"

#include <unistd.h>

#define LEDGER_SO "target/geas-out/libledger.geas.so"
#define FIXTURE "park_rows.db"
#define CLOCK_MS 1700000000000LL

/* The columns compared byte for byte, every one but the generation */
static const char* ROW_SQL =
    "SELECT contract, version, shape_hash, state, signed_at, vows, latches, "
    "errs, subtxn, flow, gen FROM geas_park WHERE pkey = ?1";
#define ROW_COLS 10

static GeasRuntime* rows_runtime(void) {
    clock_set(CLOCK_MS);
    GeasRuntime* rt = course_runtime();
    if (!rt) return NULL;
    int ok = course_bind(rt) && geas_module_load(rt, LEDGER_SO) == GEAS_OK;
    CHECK(ok, "load the saga and the ledger");
    if (!ok) {
        geas_runtime_shutdown(rt);
        return NULL;
    }
    return rt;
}

static GeasValue float_val(double f) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_FLOAT;
    v.as.f = f;
    return v;
}

/* Runs one ledger pledge and answers whether it came back Ok */
static int ledger_ok(GeasContract* c, const char* pledge, GeasValue* args, size_t n) {
    GeasValue out;
    memset(&out, 0, sizeof(out));
    GeasStatus st = geas_pledge_fulfill_sync(c, pledge, args, n, NULL, 0, &out);
    return st == GEAS_OK && out.ty == GEAS_TY_RESULT && out.tag == 0;
}

/* Parks the saga resting on its signal under "course" */
static void park_course(GeasRuntime* rt, const char* dsn) {
    GeasContract* c = NULL;
    atomic_store(&g_course_captured, 0);
    CHECK(geas_contract_sign(rt, "OrderCourse", NULL, 0, 0, &c) == GEAS_OK, "sign the saga");
    if (!c) return;
    CHECK(course_wait_select(c), "the course rests on the delivered signal");
    CHECK(geas_instance_park(c, dsn, "course") == GEAS_OK, "park the saga");
    geas_contract_break(c);
}

/* Parks a ledger with two accounts and a committed transfer under "ledger" */
static void park_ledger(GeasRuntime* rt, const char* dsn) {
    GeasVowBinding vow = { "dsn", str_val(":memory:") };
    GeasContract* c = NULL;
    CHECK(geas_contract_sign(rt, "Ledger", &vow, 1, 0, &c) == GEAS_OK, "sign the ledger");
    if (!c) return;
    GeasValue ann[3] = { int_val(1), str_val("ann"), float_val(50.0) };
    GeasValue bob[3] = { int_val(2), str_val("bob"), float_val(10.0) };
    GeasValue debit[2] = { int_val(1), float_val(20.0) };
    GeasValue credit[2] = { int_val(2), float_val(20.0) };
    CHECK(ledger_ok(c, "open", ann, 3) && ledger_ok(c, "open", bob, 3), "open two accounts");
    CHECK(ledger_ok(c, "debit", debit, 2) && ledger_ok(c, "credit", credit, 2),
          "the transfer commits");
    CHECK(geas_instance_park(c, dsn, "ledger") == GEAS_OK, "park the ledger");
    geas_contract_break(c);
}

static void park_both(const char* dsn) {
    GeasRuntime* rt = rows_runtime();
    if (!rt) return;
    park_course(rt, dsn);
    park_ledger(rt, dsn);
    geas_runtime_shutdown(rt);
}

/* ---- reading the file ---- */

/* The CREATE TABLE text the file holds for the park table, malloc'd */
static char* table_sql(const char* path) {
    sqlite3* db = NULL;
    sqlite3_stmt* stmt = NULL;
    char* text = NULL;
    if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK &&
        sqlite3_prepare_v2(db, "SELECT sql FROM sqlite_master WHERE name = 'geas_park'", -1,
                           &stmt, NULL) == SQLITE_OK &&
        sqlite3_step(stmt) == SQLITE_ROW) {
        const unsigned char* t = sqlite3_column_text(stmt, 0);
        if (t) text = strdup((const char*)t);
    }
    sqlite3_finalize(stmt);
    sqlite3_close(db);
    return text;
}

/* Compares the row under key in two files column by column, the generation
 * held only to being odd on both sides */
static int rows_equal(const char* a_path, const char* b_path, const char* key) {
    sqlite3* db[2] = { NULL, NULL };
    sqlite3_stmt* stmt[2] = { NULL, NULL };
    const char* paths[2] = { a_path, b_path };
    int is_equal = 1;
    for (int k = 0; k < 2; k++) {
        if (sqlite3_open_v2(paths[k], &db[k], SQLITE_OPEN_READONLY, NULL) != SQLITE_OK ||
            sqlite3_prepare_v2(db[k], ROW_SQL, -1, &stmt[k], NULL) != SQLITE_OK) {
            is_equal = 0;
            continue;
        }
        sqlite3_bind_blob(stmt[k], 1, key, (int)strlen(key), SQLITE_STATIC);
        if (sqlite3_step(stmt[k]) != SQLITE_ROW) is_equal = 0;
    }
    for (int col = 0; is_equal && col < ROW_COLS; col++) {
        int na = sqlite3_column_bytes(stmt[0], col);
        int nb = sqlite3_column_bytes(stmt[1], col);
        const void* pa = sqlite3_column_blob(stmt[0], col);
        const void* pb = sqlite3_column_blob(stmt[1], col);
        if (na != nb || (na > 0 && memcmp(pa, pb, (size_t)na) != 0)) {
            fprintf(stderr, "[%s] %s differs in column %d\n", TEST_NAME, key, col);
            is_equal = 0;
        }
    }
    if (is_equal) {
        is_equal = (sqlite3_column_int64(stmt[0], ROW_COLS) & 1) &&
                   (sqlite3_column_int64(stmt[1], ROW_COLS) & 1);
    }
    for (int k = 0; k < 2; k++) {
        sqlite3_finalize(stmt[k]);
        sqlite3_close(db[k]);
    }
    return is_equal;
}

/* Copies a file byte for byte, 1 on success */
static int copy_file(const char* from, const char* to) {
    FILE* in = fopen(from, "rb");
    FILE* out = in ? fopen(to, "wb") : NULL;
    int is_ok = in && out;
    char buf[4096];
    size_t n;
    while (is_ok && (n = fread(buf, 1, sizeof(buf), in)) > 0) {
        is_ok = fwrite(buf, 1, n, out) == n;
    }
    if (in) fclose(in);
    if (out && fclose(out) != 0) is_ok = 0;
    return is_ok;
}

/* ---- the checks ---- */

/* The 1.0.0 rows resume, claim, and run on today's runtime */
static void resume_fixture(const char* dsn) {
    GeasRuntime* rt = rows_runtime();
    if (!rt) return;
    GeasContract* c = NULL;
    CHECK(geas_instance_claim(rt, dsn, "course", 0, &c) == GEAS_OK, "claim the 1.0.0 saga row");
    if (c) {
        CHECK(course_deliver_and_finish(c), "the 1.0.0 saga finishes fulfilled");
        geas_contract_break(c);
    }
    GeasContract* l = NULL;
    CHECK(geas_instance_claim(rt, dsn, "ledger", 0, &l) == GEAS_OK, "claim the 1.0.0 ledger row");
    if (l) {
        CHECK(geas_contract_state(l) == GEAS_PARTIAL, "the ledger resumes partial, as it parked");
        CHECK(item_is(l, "Transfer", GEAS_ITEM_FULFILLED), "the transfer reads fulfilled");
        GeasValue debit[2] = { int_val(1), float_val(1.0) };
        CHECK(geas_pledge_fulfill_sync(l, "debit", debit, 2, NULL, 0, &(GeasValue){0}) ==
                  GEAS_ERR_STATE,
              "the committed episode stays closed");
        geas_contract_break(l);
    }
    GeasContract* gone = NULL;
    CHECK(geas_instance_resume(rt, dsn, "course", 0, &gone) == GEAS_ERR_NAME,
          "a claimed row is gone");
    geas_runtime_shutdown(rt);
}

static int emit(const char* dir) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, FIXTURE);
    unlink(path);
    park_both(path);
    if (atomic_load(&g_failures)) return 1;
    printf("[%s] wrote %s\n", TEST_NAME, path);
    return 0;
}

int main(int argc, char** argv) {
    if (argc == 3 && strcmp(argv[1], "--emit") == 0) return emit(argv[2]);
    if (argc != 2) {
        fprintf(stderr, "usage: %s DIR | --emit DIR\n", argv[0]);
        return 2;
    }
    char fixture[512];
    char copy[64];
    char fresh[64];
    snprintf(fixture, sizeof(fixture), "%s/%s", argv[1], FIXTURE);
    snprintf(copy, sizeof(copy), "target/geasrows_old_%d.db", (int)getpid());
    snprintf(fresh, sizeof(fresh), "target/geasrows_new_%d.db", (int)getpid());
    unlink(fresh);
    CHECK(copy_file(fixture, copy), "copy the fixture");

    park_both(fresh);
    char* old_sql = table_sql(fixture);
    char* new_sql = table_sql(fresh);
    CHECK(old_sql && new_sql && strcmp(old_sql, new_sql) == 0,
          "a fresh park table is the 1.0.0 CREATE TABLE text");
    free(old_sql);
    free(new_sql);
    CHECK(rows_equal(fixture, fresh, "course"), "the saga row is the 1.0.0 bytes");
    CHECK(rows_equal(fixture, fresh, "ledger"), "the ledger row is the 1.0.0 bytes");

    resume_fixture(copy);
    unlink(copy);
    unlink(fresh);
    if (atomic_load(&g_failures)) return 1;
    printf("[%s] ok\n", TEST_NAME);
    return 0;
}
