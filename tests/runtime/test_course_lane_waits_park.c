/* test_course_lane_waits_park.c: lanes that wait, across a park. The course
 * of lane_wait_course.h forks an await and a sleep on a one worker pool and
 * parks with both lanes at rest, a version 6 row whose lanes carry their
 * wait fields. A fresh runtime resumes it with every waiting lane re-armed,
 * a deadline that travels with the row and one held to its duration, a
 * child that dies at rest whose row this process claims, a release whose
 * last row another runtime claims, a row whose lanes carry wait fields of
 * zero the way a row from before waits in a lane reads, and wait fields
 * that do not hold up, each refused */
#define TEST_NAME "test_course_lane_waits_park"
#include "workflow_util.h"
#include "lane_util.h"
#include "lane_wait_course.h"

#include <sqlite3.h>
#include <sys/mman.h>
#include <sys/wait.h>

#define KILL_CODE 42

/* The fork section from the blob's end: step, count, then 21 per lane */
#define LANE_BYTES 21
#define TAIL_BYTES (8 + 2 * LANE_BYTES)

/* The echo count a child leaves for the parent */
static atomic_int* g_child_echo;

/* ---- rows ---- */

static uint8_t* flow_read(const char* dsn, const char* key, int* len) {
    sqlite3* db = NULL;
    uint8_t* flow = NULL;
    *len = 0;
    if (sqlite3_open(dsn, &db) != SQLITE_OK) return NULL;
    sqlite3_stmt* st = NULL;
    if (sqlite3_prepare_v2(db, "SELECT flow FROM geas_park WHERE pkey = ?1", -1, &st, NULL) ==
        SQLITE_OK) {
        sqlite3_bind_blob(st, 1, key, (int)strlen(key), SQLITE_STATIC);
        if (sqlite3_step(st) == SQLITE_ROW) {
            *len = sqlite3_column_bytes(st, 0);
            flow = malloc(*len > 0 ? (size_t)*len : 1);
            if (flow && *len > 0) memcpy(flow, sqlite3_column_blob(st, 0), (size_t)*len);
        }
    }
    sqlite3_finalize(st);
    sqlite3_close(db);
    return flow;
}

static int flow_write(const char* dsn, const char* key, const uint8_t* flow, int len) {
    sqlite3* db = NULL;
    if (sqlite3_open(dsn, &db) != SQLITE_OK) return 0;
    sqlite3_stmt* st = NULL;
    int is_ok = 0;
    if (sqlite3_prepare_v2(db, "UPDATE geas_park SET flow = ?1 WHERE pkey = ?2", -1, &st, NULL) ==
        SQLITE_OK) {
        sqlite3_bind_blob(st, 1, flow, len, SQLITE_STATIC);
        sqlite3_bind_blob(st, 2, key, (int)strlen(key), SQLITE_STATIC);
        is_ok = sqlite3_step(st) == SQLITE_DONE && sqlite3_changes(db) == 1;
    }
    sqlite3_finalize(st);
    sqlite3_close(db);
    return is_ok;
}

static uint32_t get_u32(const uint8_t* at) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v |= (uint32_t)at[i] << (8 * i);
    return v;
}

static int64_t get_i64(const uint8_t* at) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)at[i] << (8 * i);
    return (int64_t)v;
}

static void put_u32(uint8_t* at, uint32_t v) {
    for (int i = 0; i < 4; i++) at[i] = (uint8_t)(v >> (8 * i));
}

static void put_i64(uint8_t* at, int64_t v) {
    for (int i = 0; i < 8; i++) at[i] = (uint8_t)((uint64_t)v >> (8 * i));
}

/* Lane i's bytes inside the blob */
static uint8_t* lane_at(uint8_t* flow, int len, int i) {
    return flow + len - TAIL_BYTES + 8 + i * LANE_BYTES;
}

/* ---- runtimes ---- */

static GeasRuntime* park_runtime(void) {
    GeasRuntime* rt = lane_runtime(1);
    CHECK(rt && geas_register_contract(rt, &wait_desc) == GEAS_OK, "the contract registers");
    return rt;
}

/* Signs a fork of an await and a sleep at 1000 and parks it at rest */
static void park_at_rest(const char* dsn, const char* key) {
    order_reset();
    clock_set(1000);
    lanes_set(2, &L_AWAIT, &L_SLEEP, NULL, NULL);
    GeasRuntime* rt = park_runtime();
    if (!rt) return;
    GeasContract* c = sign_forked(rt, "LaneWaits");
    CHECK(c && lanes_rest(c), "both lanes rest");
    CHECK(c && geas_instance_park(c, dsn, key) == GEAS_OK, "the fork parks at rest");
    geas_runtime_shutdown(rt);
}

/* Resumes key at now, answers the instance and its runtime */
static GeasContract* resume_at(const char* dsn, const char* key, int64_t now, GeasRuntime** rt) {
    clock_set(now);
    *rt = park_runtime();
    if (!*rt) return NULL;
    GeasContract* c = NULL;
    CHECK(geas_instance_resume(*rt, dsn, key, 0, &c) == GEAS_OK && c, "the row resumes");
    /* The course's entry re-arms the lanes; once it settled they are on the
     * pool or at rest */
    if (c) settle(c);
    return c;
}

/* go, then the sleep's deadline, then the end */
static void drive_to_end(GeasContract* c, const char* what) {
    CHECK(signal_go(c, 4) == GEAS_OK, "go delivered");
    clock_set(1000 + W_SLEEP_MS);
    geas_instance_tick(c);
    CHECK(settle_end(c) == GEAS_COURSE_FINISHED, what);
    CHECK(slot_int(1) == 40 && slot_int(3) == 1, "both lanes ran past their waits");
}

/* ---- at rest and back ---- */

static void test_row_bytes(const char* dsn) {
    park_at_rest(dsn, "rest");
    int len = 0;
    uint8_t* flow = flow_read(dsn, "rest", &len);
    CHECK(flow && len > TAIL_BYTES && flow[4] == 6, "a fork at rest writes version 6");
    if (!flow || len <= TAIL_BYTES) return;
    uint8_t* a = lane_at(flow, len, 0);
    uint8_t* b = lane_at(flow, len, 1);
    CHECK(a[0] == GEAS_LANE_WAITING && get_u32(a + 1) == W_AWAIT, "the await lane rests at step 2");
    CHECK(get_i64(a + 9) == 0 && get_u32(a + 17) == W_AWAIT, "with no deadline and its step");
    CHECK(b[0] == GEAS_LANE_WAITING && get_u32(b + 1) == W_SLEEP, "the sleep lane rests at step 5");
    CHECK(get_i64(b + 9) == 1000 + W_SLEEP_MS && get_u32(b + 17) == W_SLEEP,
          "with its deadline and its step");
    free(flow);
}

static void test_resume(const char* dsn) {
    park_at_rest(dsn, "resume");
    order_reset();
    GeasRuntime* rt = NULL;
    GeasContract* c = resume_at(dsn, "resume", 1050, &rt);
    if (!c) return;
    CHECK(lanes_rest(c), "the resumed lanes rest again");
    CHECK(lane_of(c, 0).state == GEAS_LANE_WAITING && lane_of(c, 1).state == GEAS_LANE_WAITING,
          "every waiting lane is re-armed");
    CHECK(info_of(c).wait_due_ms == 1000 + W_SLEEP_MS, "the deadline came with the row");
    clock_set(1000 + W_SLEEP_MS - 1);
    geas_instance_tick(c);
    CHECK(lanes_rest(c) && lane_of(c, 1).state == GEAS_LANE_WAITING, "not due a moment early");
    drive_to_end(c, "the resumed fork runs to its end");
    CHECK(atomic_load(&g_runs[P_ECHO]) == 1, "the echo ran once");
    geas_runtime_shutdown(rt);
}

/* A deadline past at the resume is met on the re-arm; one past its
 * duration from now is held to it */
static void test_deadline(const char* dsn) {
    park_at_rest(dsn, "late");
    order_reset();
    GeasRuntime* rt = NULL;
    GeasContract* c = resume_at(dsn, "late", 1300, &rt);
    CHECK(c && lanes_rest(c) && lane_of(c, 1).state == GEAS_LANE_DONE,
          "a deadline past at the resume is met at once");
    if (rt) geas_runtime_shutdown(rt);

    park_at_rest(dsn, "far");
    int len = 0;
    uint8_t* flow = flow_read(dsn, "far", &len);
    if (flow && len > TAIL_BYTES) {
        put_i64(lane_at(flow, len, 1) + 9, 999999);
        CHECK(flow_write(dsn, "far", flow, len), "a far deadline is written");
    }
    free(flow);
    order_reset();
    c = resume_at(dsn, "far", 1000, &rt);
    CHECK(c && lanes_rest(c), "the lanes rest");
    CHECK(c && info_of(c).wait_due_ms == 1000 + W_SLEEP_MS, "held to the sleep's own length");
    if (c) drive_to_end(c, "and the fork ends on time");
    if (rt) geas_runtime_shutdown(rt);
}

/* ---- a claim in another process ---- */

static void child_rest(const char* dsn, const char* key, int is_release) {
    order_reset();
    clock_set(1000);
    lanes_set(2, &L_AWAIT, &L_SLEEP, NULL, NULL);
    GeasRuntime* rt = park_runtime();
    GeasContract* c = rt ? lane_sign(rt, "LaneWaits") : NULL;
    if (!c || geas_contract_set_autopark(c, dsn, key) != GEAS_OK) _exit(2);
    if (geas_signal(c, "arm", NULL, 0) != GEAS_OK || !lanes_rest(c)) _exit(2);
    if (is_release && geas_contract_release(c) != GEAS_OK) _exit(2);
    atomic_store(g_child_echo, atomic_load(&g_runs[P_ECHO]));
    _exit(KILL_CODE);
}

static int child_dies(const char* dsn, const char* key, int is_release) {
    fflush(NULL);
    pid_t pid = fork();
    CHECK(pid >= 0, "fork");
    if (pid < 0) return 0;
    if (pid == 0) child_rest(dsn, key, is_release);
    int status = 0;
    CHECK(waitpid(pid, &status, 0) == pid, "the child is reaped");
    int is_dead = WIFEXITED(status) && WEXITSTATUS(status) == KILL_CODE;
    CHECK(is_dead, "the child left its lanes at rest");
    return is_dead;
}

static void claim_round(const char* dsn, const char* key, int is_release) {
    atomic_store(g_child_echo, -1);
    if (!child_dies(dsn, key, is_release)) return;
    CHECK(atomic_load(g_child_echo) == 0, "the child ran nothing past the waits");
    order_reset();
    clock_set(1000);
    GeasRuntime* rt = park_runtime();
    if (!rt) return;
    GeasContract* c = NULL;
    CHECK(geas_instance_claim(rt, dsn, key, 0, &c) == GEAS_OK && c, "the row is claimed");
    if (c) settle(c);
    CHECK(c && lanes_rest(c) && lane_of(c, 0).state == GEAS_LANE_WAITING,
          "the claimed lanes wait again");
    if (c) drive_to_end(c, "the claimed fork runs to its end");
    CHECK(atomic_load(&g_runs[P_ECHO]) == 1, "the echo ran once, here");
    geas_runtime_shutdown(rt);
}

static void test_claims(const char* dsn) {
    claim_round(dsn, "claim", 0);
    claim_round(dsn, "released", 1);
}

/* ---- older rows and rows that do not hold up ---- */

/* Lanes entered at their steps with no wait fields: they poll their waits
 * fresh, the sleep's deadline from the resume */
static void test_zero_fields(const char* dsn) {
    park_at_rest(dsn, "zero");
    int len = 0;
    uint8_t* flow = flow_read(dsn, "zero", &len);
    if (flow && len > TAIL_BYTES) {
        for (int i = 0; i < 2; i++) {
            uint8_t* lane = lane_at(flow, len, i);
            lane[0] = GEAS_LANE_ENTERED;
            put_i64(lane + 9, 0);
            put_u32(lane + 17, 0);
        }
        CHECK(flow_write(dsn, "zero", flow, len), "the zeroed row is written");
    }
    free(flow);
    order_reset();
    GeasRuntime* rt = NULL;
    GeasContract* c = resume_at(dsn, "zero", 1000, &rt);
    CHECK(c && lanes_rest(c) && lane_of(c, 1).state == GEAS_LANE_WAITING,
          "a row with no wait fields waits again");
    if (c) drive_to_end(c, "and runs to its end");
    if (rt) geas_runtime_shutdown(rt);
}

static void expect_refused(const char* dsn, const uint8_t* orig, int len, int lane, int off,
                           int width, int64_t v, const char* what) {
    uint8_t* flow = malloc((size_t)len);
    if (!flow) return;
    memcpy(flow, orig, (size_t)len);
    uint8_t* at = lane_at(flow, len, lane) + off;
    if (width == 1) at[0] = (uint8_t)v;
    else if (width == 4) put_u32(at, (uint32_t)v);
    else put_i64(at, v);
    CHECK(flow_write(dsn, "bad", flow, len), "the mutated row is written");
    free(flow);
    GeasRuntime* rt = park_runtime();
    if (!rt) return;
    GeasContract* c = NULL;
    GeasStatus st = geas_instance_resume(rt, dsn, "bad", 0, &c);
    if (st != GEAS_ERR_TYPE) fprintf(stderr, "[%s] %s: %d\n", TEST_NAME, what, st);
    CHECK(st == GEAS_ERR_TYPE && !c, what);
    geas_runtime_shutdown(rt);
}

static void test_malformed(const char* dsn) {
    park_at_rest(dsn, "bad");
    int len = 0;
    uint8_t* orig = flow_read(dsn, "bad", &len);
    CHECK(orig && len > TAIL_BYTES, "the row has a fork section");
    if (!orig || len <= TAIL_BYTES) return;
    expect_refused(dsn, orig, len, 0, 17, 4, 0, "a waiting lane that names no step is refused");
    expect_refused(dsn, orig, len, 0, 17, 4, W_ECHO, "a wait step off the lane's is refused");
    expect_refused(dsn, orig, len, 1, 17, 4, 0, "a deadline with no step is refused");
    expect_refused(dsn, orig, len, 0, 0, 1, GEAS_LANE_DONE, "wait fields on a done lane are refused");
    expect_refused(dsn, orig, len, 0, 0, 1, GEAS_LANE_IDLE, "wait fields on an idle lane are refused");
    expect_refused(dsn, orig, len, 0, 0, 1, GEAS_LANE_WAITING + 1, "a state past waiting is refused");
    CHECK(flow_write(dsn, "bad", orig, len), "the row is put back");
    order_reset();
    GeasRuntime* rt = NULL;
    GeasContract* c = resume_at(dsn, "bad", 1000, &rt);
    if (c) drive_to_end(c, "the row as written still resumes");
    if (rt) geas_runtime_shutdown(rt);
    free(orig);
}

int main(void) {
    g_child_echo = mmap(NULL, sizeof(atomic_int), PROT_READ | PROT_WRITE,
                        MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (g_child_echo == MAP_FAILED) {
        fprintf(stderr, "[%s] FAIL: mmap\n", TEST_NAME);
        return 1;
    }
    char dir[] = "/tmp/geas_lane_waits_park_XXXXXX";
    if (!mkdtemp(dir)) {
        fprintf(stderr, "[%s] FAIL: mkdtemp\n", TEST_NAME);
        return 1;
    }
    char dsn[300];
    snprintf(dsn, sizeof(dsn), "%s/park.db", dir);
    test_row_bytes(dsn);
    test_resume(dsn);
    test_deadline(dsn);
    test_claims(dsn);
    test_zero_fields(dsn);
    test_malformed(dsn);
    unlink(dsn);
    rmdir(dir);
    munmap(g_child_echo, sizeof(atomic_int));
    int failures = atomic_load(&g_failures);
    if (failures) {
        fprintf(stderr, "[%s] %d check(s) failed\n", TEST_NAME, failures);
        return 1;
    }
    printf("[%s] ok\n", TEST_NAME);
    return 0;
}
