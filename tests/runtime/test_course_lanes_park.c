/* test_course_lanes_park.c: a fork across a park. Handwritten course and
 * lane functions in the emitted shape, on a one worker pool so the lanes run
 * in queue order and every row is the same bytes each run, parked by
 * autopark into SQLite and stood back up in a fresh runtime.
 *
 * The crash rounds fork a child that signs, arms autopark, and dies with
 * _exit right after one checkpoint, the course's or a lane's, or inside one
 * pledge body. The parent resumes the row and drives the course to its end,
 * and the run counts the two processes share say every call ran at least
 * once and no call a checkpoint recorded ran again. The other cases claim a
 * row a child left inside a lane's retry wait, carry a fork through an
 * amends block and drop it with a restarted course, refuse version 6 rows
 * that do not hold up, read a version 4 row, and hold the version 5 blob a
 * course with no fork in flight writes to its bytes. */

#define TEST_NAME "test_course_lanes_park"
#include "workflow_util.h"
#include "lane_util.h"

#include <geas/geas_wire.h>
#include <sqlite3.h>
#include <sys/mman.h>
#include <sys/wait.h>

#define KILL_CODE    42
#define NO_KILL_CODE 43

/* ---- what both processes see ---- */

enum { P_PRE = 0, P_A1, P_A2, P_B1, P_C1, P_C2, P_POST, P_COUNT, S_ARM = P_COUNT };

typedef struct Shared {
    atomic_int   runs[P_COUNT];
    atomic_int   kill_at;     /* the step whose checkpoint the child dies after */
    atomic_int   kill_body;   /* the pledge whose body the child dies in */
    atomic_int   b1_fails;    /* b1's first run fails, for the retry wait */
    atomic_llong now;
    atomic_llong result;
} Shared;

static Shared* g_shared;
static int     g_is_child;

static void shared_reset(int kill_at, int kill_body) {
    for (int i = 0; i < P_COUNT; i++) atomic_store(&g_shared->runs[i], 0);
    atomic_store(&g_shared->kill_at, kill_at);
    atomic_store(&g_shared->kill_body, kill_body);
    atomic_store(&g_shared->b1_fails, 0);
    atomic_store(&g_shared->now, 0);
    atomic_store(&g_shared->result, 0);
}

static int runs(int p) { return atomic_load(&g_shared->runs[p]); }

static void die(void) {
    atomic_store(&g_shared->now, (long long)fake_now(NULL));
    _exit(KILL_CODE);
}

/* The child's sleep dies the moment a retry waits */
static void die_sleep(void* user, uint64_t ms) {
    (void)user;
    (void)ms;
    die();
}

#define CHECKPOINT(ctx, f)                                                    \
    do {                                                                      \
        GeasStatus ck = geas_course_checkpoint((ctx), (f));                   \
        STOP_ON(ck);                                                          \
        if (g_is_child && atomic_load(&g_shared->kill_at) == (int)(f)->step)  \
            die();                                                            \
    } while (0)

/* ---- bodies ---- */

static GeasStatus step_body(void* ctx, int p, const GeasValue* args, size_t nargs,
                            int64_t value, GeasValue* out) {
    if (nargs != 1 || args[0].ty != GEAS_TY_INT) return GEAS_ERR_TYPE;
    int n = atomic_fetch_add(&g_shared->runs[p], 1);
    if (g_is_child && atomic_load(&g_shared->kill_body) == p) die();
    if (p == P_B1 && n == 0 && atomic_load(&g_shared->b1_fails)) return GEAS_ERR_STORE;
    return ok_int(ctx, value, out);
}

static GeasStatus b_pre(void* c, const GeasValue* a, size_t n, GeasValue* o) {
    return step_body(c, P_PRE, a, n, n == 1 ? a[0].as.i + 1 : 0, o);
}
static GeasStatus b_a1(void* c, const GeasValue* a, size_t n, GeasValue* o) {
    return step_body(c, P_A1, a, n, n == 1 ? a[0].as.i * 10 : 0, o);
}
static GeasStatus b_a2(void* c, const GeasValue* a, size_t n, GeasValue* o) {
    return step_body(c, P_A2, a, n, n == 1 ? a[0].as.i + 1 : 0, o);
}
static GeasStatus b_b1(void* c, const GeasValue* a, size_t n, GeasValue* o) {
    return step_body(c, P_B1, a, n, n == 1 ? a[0].as.i + 100 : 0, o);
}
static GeasStatus b_c1(void* c, const GeasValue* a, size_t n, GeasValue* o) {
    return step_body(c, P_C1, a, n, n == 1 ? a[0].as.i * 2 : 0, o);
}
static GeasStatus b_c2(void* c, const GeasValue* a, size_t n, GeasValue* o) {
    return step_body(c, P_C2, a, n, n == 1 ? a[0].as.i + 5 : 0, o);
}
static GeasStatus b_post(void* c, const GeasValue* a, size_t n, GeasValue* o) {
    return step_body(c, P_POST, a, n, n == 1 ? a[0].as.i : 0, o);
}

/* ---- the course ---- */

/* One call of the pledge on slot from into slot into, Err firing */
#define CALL(p, from, into)                                                   \
    do {                                                                      \
        GeasValue a[1] = { f->slots[(from)] };                                \
        GeasStatus cs = geas_course_call(ctx, f, (p), a, 1, &f->slots[(into)]); \
        STOP_ON(cs);                                                          \
        if (!unwrap_ok(&f->slots[(into)])) return GEAS_COURSE_FIRED;          \
    } while (0)

/* Lane 0, steps 3 and 4: a1 then a2 into slot 1 */
static uint32_t lane_a(void* ctx, GeasCourseFrame* f) {
    switch (f->step) {
    case 0:
    case 3: goto step_3;
    case 4: goto step_4;
    default: f->status = GEAS_ERR_STATE; return GEAS_COURSE_STOPPED;
    }
step_3:
    CALL(P_A1, 0, 1);
    f->step = 4;
    CHECKPOINT(ctx, f);
step_4:
    CALL(P_A2, 1, 1);
    return GEAS_COURSE_DONE;
}

/* Lane 1, step 5: b1 into slot 2 */
static uint32_t lane_b(void* ctx, GeasCourseFrame* f) {
    if (f->step != 0 && f->step != 5) {
        f->status = GEAS_ERR_STATE;
        return GEAS_COURSE_STOPPED;
    }
    CALL(P_B1, 0, 2);
    return GEAS_COURSE_DONE;
}

/* Lane 2, steps 6 and 7: c1 then c2 into slot 3 */
static uint32_t lane_c(void* ctx, GeasCourseFrame* f) {
    switch (f->step) {
    case 0:
    case 6: goto step_6;
    case 7: goto step_7;
    default: f->status = GEAS_ERR_STATE; return GEAS_COURSE_STOPPED;
    }
step_6:
    CALL(P_C1, 0, 3);
    f->step = 7;
    CHECKPOINT(ctx, f);
step_7:
    CALL(P_C2, 3, 3);
    return GEAS_COURSE_DONE;
}

static const GeasCourseLane park_lanes[] = { { lane_a, 3, 4 }, { lane_b, 5, 5 }, { lane_c, 6, 7 } };

/* await arm, the host's go ahead to arm autopark first, at step 9; then
 * pre(2), the fork, and post of the three lanes' sum: 3, then 31, 103, and
 * 11, then 145 */
static uint32_t park_course(void* ctx, GeasCourseFrame* f) {
    uint32_t ready;
    uint32_t fired;
    switch (f->step) {
    case 0: break;
    case 1: goto step_1;
    case 2: goto step_2;
    case 8: goto step_8;
    case 9: goto step_9;
    default: f->status = GEAS_ERR_STATE; return GEAS_COURSE_STOPPED;
    }
    f->step = 9;
step_9: {
        GeasStatus st = geas_course_await(ctx, f, S_ARM, 0, 0, &ready, &f->slots[4]);
        STOP_ON(st);
    }
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    f->slots[0] = int_val(2);
    f->step = 1;
    CHECKPOINT(ctx, f);
step_1:
    CALL(P_PRE, 0, 0);
    f->step = 2;
    CHECKPOINT(ctx, f);
step_2: {
        GeasStatus st = geas_course_fork(ctx, f, park_lanes, 3, &ready, &fired);
        STOP_ON(st);
    }
    if (ready != GEAS_COURSE_READY) return GEAS_COURSE_SUSPENDED;
    if (fired != UINT32_MAX) return GEAS_COURSE_DONE;
    f->slots[4] = int_val(f->slots[1].as.i + f->slots[2].as.i + f->slots[3].as.i);
    f->step = 8;
    CHECKPOINT(ctx, f);
step_8:
    CALL(P_POST, 4, 4);
    atomic_store(&g_shared->result, f->slots[4].as.i);
    return GEAS_COURSE_DONE;
}

static const GeasPledgeDesc park_pledges[] = {
    { "pre", NULL, 1, b_pre, -1 }, { "a1", NULL, 1, b_a1, -1 }, { "a2", NULL, 1, b_a2, -1 },
    { "b1", NULL, 1, b_b1, -1 },   { "c1", NULL, 1, b_c1, -1 }, { "c2", NULL, 1, b_c2, -1 },
    { "post", NULL, 1, b_post, -1 }, { "arm", NULL, 0, NULL, -1 },
};
static const uint8_t park_kinds[] = { 0, 0, 0, 0, 0, 0, 0, GEAS_KIND_SIGNAL };
static const GeasTermDesc park_terms[] = {
    { 0 }, { 0 }, { 0 }, { .retry_count = 1, .retry_every_ms = 60000 }, { 0 }, { 0 }, { 0 }, { 0 },
};
static const GeasContractDesc park_fork = {
    .name = "ParkFork", .version = 1, .shape_hash = 0x81,
    .npledges = P_COUNT + 1, .pledges = park_pledges, .pledge_kinds = park_kinds,
    .pledge_terms = park_terms,
    .course_fn = park_course, .course_nslots = 5, .course_hash = 0xe1,
};

/* The same contract at version 2, through an amends block that keeps the
 * course, and one that restarts it */
static const char* const park_old_items[] = { "pre", "a1", "a2", "b1", "c1", "c2", "post", "arm" };
static const int32_t park_item_map[] = { 0, 1, 2, 3, 4, 5, 6, 7 };
static const GeasAmendDesc keep_amends[] = { {
    .from_version = 1, .from_shape_hash = 0x81, .from_course_hash = 0xe1,
    .nold_items = P_COUNT + 1, .old_items = park_old_items, .item_map = park_item_map,
} };
static const GeasAmendDesc restart_amends[] = { {
    .from_version = 1, .restart_course = 1, .from_shape_hash = 0x81, .from_course_hash = 0xe1,
    .nold_items = P_COUNT + 1, .old_items = park_old_items, .item_map = park_item_map,
} };
static const GeasContractDesc park_keep = {
    .name = "ParkFork", .version = 2, .shape_hash = 0x82,
    .npledges = P_COUNT + 1, .pledges = park_pledges, .pledge_kinds = park_kinds,
    .pledge_terms = park_terms,
    .course_fn = park_course, .course_nslots = 5, .course_hash = 0xe1,
    .namends = 1, .amends = keep_amends,
};
static const GeasContractDesc park_restart = {
    .name = "ParkFork", .version = 2, .shape_hash = 0x82,
    .npledges = P_COUNT + 1, .pledges = park_pledges, .pledge_kinds = park_kinds,
    .pledge_terms = park_terms,
    .course_fn = park_course, .course_nslots = 5, .course_hash = 0xe1,
    .namends = 1, .amends = restart_amends,
};

/* ---- runtimes and rows ---- */

static GeasRuntime* park_runtime(const GeasContractDesc* desc) {
    GeasRuntime* rt = lane_runtime(1);
    CHECK(rt && geas_register_contract(rt, desc) == GEAS_OK, "the contract registers");
    return rt;
}

/* The flow blob of the row under key, malloc'd, NULL when none */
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
        is_ok = sqlite3_step(st) == SQLITE_DONE;
    }
    sqlite3_finalize(st);
    sqlite3_close(db);
    return is_ok;
}

static uint32_t blob_version(const char* dsn, const char* key) {
    int len = 0;
    uint8_t* flow = flow_read(dsn, key, &len);
    uint32_t version = flow && len >= 8 ? flow[4] | (uint32_t)flow[5] << 8 : 0;
    free(flow);
    return version;
}

static void put_u32(uint8_t* at, uint32_t v) {
    for (int i = 0; i < 4; i++) at[i] = (uint8_t)(v >> (8 * i));
}

/* ---- the crash rounds ---- */

static void child_run(const char* dsn, const char* key, int is_claim) {
    g_is_child = 1;
    clock_set(1000);
    GeasRuntime* rt = park_runtime(&park_fork);
    if (!rt) _exit(2);
    if (is_claim && geas_runtime_set_clock(rt, fake_now, die_sleep, NULL) != GEAS_OK) _exit(2);
    GeasContract* c = lane_sign(rt, "ParkFork");
    if (!c || geas_contract_set_autopark(c, dsn, key) != GEAS_OK) _exit(2);
    if (geas_signal(c, "arm", NULL, 0) != GEAS_OK) _exit(2);
    settle_end(c);
    _exit(NO_KILL_CODE);
}

/* Runs a child to its kill point, 1 when it died there */
static int child_dies(const char* dsn, const char* key, int is_claim) {
    fflush(NULL);
    pid_t pid = fork();
    CHECK(pid >= 0, "fork");
    if (pid < 0) return 0;
    if (pid == 0) child_run(dsn, key, is_claim);
    int status = 0;
    CHECK(waitpid(pid, &status, 0) == pid, "the child is reaped");
    int is_dead = WIFEXITED(status) && WEXITSTATUS(status) == KILL_CODE;
    CHECK(is_dead, "the child died at its point");
    atomic_store(&g_shared->kill_at, 0);
    atomic_store(&g_shared->kill_body, -1);
    clock_set((int64_t)atomic_load(&g_shared->now));
    return is_dead;
}

/* Every call once, the one twice_ok names once or twice */
static void check_runs(int twice_ok, const char* what) {
    for (int p = 0; p < P_COUNT; p++) {
        int n = runs(p);
        int is_ok = p == twice_ok ? n == 2 : n == 1;
        if (!is_ok) fprintf(stderr, "[%s] %s: pledge %d ran %d times\n", TEST_NAME, what, p, n);
        CHECK(is_ok, "every call at least once, a recorded call never again");
    }
}

/* Resumes key in a fresh runtime, drives it to its end, answers the state */
static uint32_t resume_and_finish(const GeasContractDesc* desc, const char* dsn, const char* key) {
    GeasRuntime* rt = park_runtime(desc);
    if (!rt) return GEAS_COURSE_NONE;
    GeasContract* c = NULL;
    GeasStatus st = geas_instance_resume(rt, dsn, key, 0, &c);
    CHECK(st == GEAS_OK && c, "the row resumes");
    uint32_t state = c ? settle_end(c) : GEAS_COURSE_NONE;
    geas_runtime_shutdown(rt);
    return state;
}

static void kill_round(const char* dsn, int kill_at, int kill_body, uint32_t version) {
    char key[32];
    snprintf(key, sizeof(key), "fork-%d-%d", kill_at, kill_body);
    shared_reset(kill_at, kill_body);
    if (!child_dies(dsn, key, 0)) return;
    if (version) CHECK(blob_version(dsn, key) == version, "the row's flow version");
    CHECK(resume_and_finish(&park_fork, dsn, key) == GEAS_COURSE_FINISHED,
          "the resumed course runs to its end");
    CHECK(atomic_load(&g_shared->result) == 145, "with every lane's value");
    char what[48];
    snprintf(what, sizeof(what), "round %d/%d", kill_at, kill_body);
    check_runs(kill_body, what);
}

static void test_crash_rounds(const char* dsn) {
    kill_round(dsn, 2, -1, 5);
    kill_round(dsn, 4, -1, 6);
    kill_round(dsn, 7, -1, 6);
    kill_round(dsn, 8, -1, 5);
    kill_round(dsn, 0, P_A2, 6);
    kill_round(dsn, 0, P_B1, 6);
    kill_round(dsn, 0, P_C2, 6);
    kill_round(dsn, 0, P_POST, 5);
}

/* ---- a claim in another process ---- */

/* The child's row stands in b1's retry wait, lane 0 done; this process
 * claims it, lane 0 never runs again and b1 makes its second attempt */
static void test_claim(const char* dsn) {
    shared_reset(0, -1);
    atomic_store(&g_shared->b1_fails, 1);
    if (!child_dies(dsn, "claim", 1)) return;
    CHECK(blob_version(dsn, "claim") == 6, "the row carries the fork");
    GeasRuntime* rt = park_runtime(&park_fork);
    if (!rt) return;
    GeasContract* c = NULL;
    CHECK(geas_instance_claim(rt, dsn, "claim", 0, &c) == GEAS_OK && c, "the row is claimed");
    CHECK(c && settle_end(c) == GEAS_COURSE_FINISHED, "the claimed fork runs to its end");
    CHECK(atomic_load(&g_shared->result) == 145, "with every lane's value");
    CHECK(runs(P_A1) == 1 && runs(P_A2) == 1, "the lane that ended never ran again");
    CHECK(runs(P_B1) == 2, "the lane in its retry wait made its second attempt");
    GeasContract* again = NULL;
    CHECK(geas_instance_claim(rt, dsn, "claim", 0, &again) == GEAS_ERR_NAME && !again,
          "the row is gone");
    geas_runtime_shutdown(rt);
}

/* ---- an amends block keeps the fork or restarts the course ---- */

static void test_amend(const char* dsn) {
    shared_reset(4, -1);
    if (!child_dies(dsn, "amend", 0)) return;
    int len = 0;
    uint8_t* row = flow_read(dsn, "amend", &len);
    CHECK(resume_and_finish(&park_keep, dsn, "amend") == GEAS_COURSE_FINISHED,
          "the amended fork runs to its end");
    CHECK(atomic_load(&g_shared->result) == 145, "with every lane's value");
    check_runs(-1, "amend keep");

    for (int p = 0; p < P_COUNT; p++) atomic_store(&g_shared->runs[p], 0);
    CHECK(row && flow_write(dsn, "amend", row, len), "the row is put back");
    CHECK(resume_and_finish(&park_restart, dsn, "amend") == GEAS_COURSE_FINISHED,
          "the restarted course runs to its end");
    CHECK(runs(P_PRE) == 1 && runs(P_A1) == 1, "from step 0, the fork dropped");
    free(row);
}

/* ---- version 6 rows that do not hold up ---- */

/* The fork section's bytes from the blob's end: step, count, then 21 per lane */
#define TAIL_BYTES (8 + 3 * 21)

static void expect_refused(const char* dsn, const uint8_t* flow, int len, const char* what) {
    CHECK(flow_write(dsn, "bad", flow, len), "the mutated row is written");
    GeasRuntime* rt = park_runtime(&park_fork);
    if (!rt) return;
    GeasContract* c = NULL;
    GeasStatus st = geas_instance_resume(rt, dsn, "bad", 0, &c);
    if (st != GEAS_ERR_TYPE) fprintf(stderr, "[%s] %s: %d\n", TEST_NAME, what, st);
    CHECK(st == GEAS_ERR_TYPE && !c, what);
    geas_runtime_shutdown(rt);
}

/* One mutation of the tail: a u32 at off from the tail's start, or a byte */
static void mutate_u32(const char* dsn, const uint8_t* orig, int len, int off, uint32_t v,
                       const char* what) {
    uint8_t* flow = malloc((size_t)len);
    if (!flow) return;
    memcpy(flow, orig, (size_t)len);
    put_u32(flow + len - TAIL_BYTES + off, v);
    expect_refused(dsn, flow, len, what);
    free(flow);
}

static void mutate_u8(const char* dsn, const uint8_t* orig, int len, int off, uint8_t v,
                      const char* what) {
    uint8_t* flow = malloc((size_t)len);
    if (!flow) return;
    memcpy(flow, orig, (size_t)len);
    flow[len - TAIL_BYTES + off] = v;
    expect_refused(dsn, flow, len, what);
    free(flow);
}

/* A together call beside the fork: ncalls 1 and one call with no outcome */
static void mutate_join(const char* dsn, const uint8_t* orig, int len) {
    uint8_t* flow = malloc((size_t)len + 5);
    if (!flow) return;
    int at = len - TAIL_BYTES;
    memcpy(flow, orig, (size_t)at);
    put_u32(flow + at - 8, 2);
    put_u32(flow + at - 4, 1);
    put_u32(flow + at, P_A1);
    flow[at + 4] = 0;
    memcpy(flow + at + 5, orig + at, TAIL_BYTES);
    expect_refused(dsn, flow, len + 5, "a fork beside a together is refused");
    free(flow);
}

static void test_malformed(const char* dsn) {
    shared_reset(4, -1);
    if (!child_dies(dsn, "bad", 0)) return;
    int len = 0;
    uint8_t* orig = flow_read(dsn, "bad", &len);
    CHECK(orig && len > TAIL_BYTES, "the row has a fork section");
    if (!orig || len <= TAIL_BYTES) return;
    mutate_u32(dsn, orig, len, 0, 9, "a fork step off the frame's is refused");
    mutate_u32(dsn, orig, len, 0, 0, "a count with no fork step is refused");
    mutate_u32(dsn, orig, len, 4, 0, "a fork with no lanes is refused");
    mutate_u32(dsn, orig, len, 4, 0xfffffff0u, "a lane count past the bytes is refused");
    mutate_u32(dsn, orig, len, 4, 2, "bytes left over are refused");
    mutate_u8(dsn, orig, len, 8, 6, "a lane state past cancelled is refused");
    mutate_u32(dsn, orig, len, 8 + 21 + 5, 7, "a status on a lane not stopped is refused");
    mutate_u8(dsn, orig, len, 8 + 42 + 9, 1, "a lane's wait due is refused");
    mutate_u8(dsn, orig, len, 8 + 17, 1, "a lane's wait step is refused");
    mutate_join(dsn, orig, len);
    expect_refused(dsn, orig, len - 1, "a truncated fork section is refused");

    /* A step outside the lane's own reads back and halts at the fork's poll */
    uint8_t* flow = malloc((size_t)len);
    if (flow) {
        memcpy(flow, orig, (size_t)len);
        put_u32(flow + len - TAIL_BYTES + 9, 9);
        CHECK(flow_write(dsn, "bad", flow, len), "the stepped row is written");
        uint32_t state = resume_and_finish(&park_fork, dsn, "bad");
        CHECK(state == GEAS_COURSE_HALTED, "a lane step outside its range halts the course");
        free(flow);
    }
    CHECK(flow_write(dsn, "bad", orig, len), "the row is put back");
    for (int p = 0; p < P_COUNT; p++) atomic_store(&g_shared->runs[p], 0);
    CHECK(resume_and_finish(&park_fork, dsn, "bad") == GEAS_COURSE_FINISHED,
          "the row as written still resumes");
    free(orig);
}

/* ---- older rows, and the version 5 bytes ---- */

/* A row from before the fork, at step 2, read as version 4 */
static void test_old_row(const char* dsn) {
    shared_reset(2, -1);
    if (!child_dies(dsn, "old", 0)) return;
    int len = 0;
    uint8_t* flow = flow_read(dsn, "old", &len);
    CHECK(flow && len > 8 && flow[4] == 5, "a row before the fork is version 5");
    if (flow && len > 8) {
        put_u32(flow + 4, 4);
        CHECK(flow_write(dsn, "old", flow, len), "rewritten as version 4");
    }
    free(flow);
    CHECK(resume_and_finish(&park_fork, dsn, "old") == GEAS_COURSE_FINISHED,
          "a version 4 row runs its fork");
    check_runs(-1, "old row");
}

static atomic_int g_parked;
static const char* g_park_dsn;

static uint32_t wait_course(void* ctx, GeasCourseFrame* f) {
    uint32_t ready;
    GeasValue payload;
    if (f->step == 0) {
        f->slots[0] = int_val(7);
        f->step = 1;
        GeasStatus st = geas_course_checkpoint(ctx, f);
        STOP_ON(st);
    }
    GeasStatus st = geas_course_await(ctx, f, 0, 0, 0, &ready, &payload);
    STOP_ON(st);
    return ready == GEAS_COURSE_READY ? GEAS_COURSE_DONE : GEAS_COURSE_SUSPENDED;
}

static const GeasPledgeDesc wait_pledges[] = { { "go", NULL, 0, NULL, -1 } };
static const uint8_t wait_kinds[] = { GEAS_KIND_SIGNAL };
static const GeasContractDesc wait_desc = {
    .name = "WaitOne", .version = 1, .shape_hash = 0x83,
    .npledges = 1, .pledges = wait_pledges, .pledge_kinds = wait_kinds,
    .course_fn = wait_course, .course_nslots = 1, .course_hash = 0x0123456789abcdefull,
};

static void out_le(uint8_t** at, uint64_t v, int n) {
    for (int i = 0; i < n; i++) *(*at)++ = i < 8 ? (uint8_t)(v >> (8 * i)) : 0;
}

/* The version 5 blob of WaitOne at its await, built by hand */
static int expected_blob(uint8_t* buf) {
    uint8_t* at = buf;
    memcpy(at, "GFLW", 4);
    at += 4;
    out_le(&at, 5, 4);
    out_le(&at, 1000, 8);           /* signed_ms */
    out_le(&at, 0, 1);              /* term_lapsed */
    out_le(&at, 0, 4);              /* next_seq */
    out_le(&at, 1, 4);              /* npledges */
    out_le(&at, 1000, 8);           /* eligible at sign */
    out_le(&at, 0, 1 + 4 + 1 + 4 + 8);
    out_le(&at, 0, 4);              /* nsubs */
    out_le(&at, 0, 4);              /* nremedies */
    out_le(&at, 1, 1);              /* has_course */
    out_le(&at, 0x0123456789abcdefull, 8);
    out_le(&at, GEAS_COURSE_WAITING, 1);
    out_le(&at, 1, 4);              /* step */
    out_le(&at, 0, 4 + 8 + 4);      /* status, wait_due_ms, wait_step */
    out_le(&at, 1, 4);              /* nslots */
    out_le(&at, 1, 1);
    GeasValue seven = int_val(7);
    size_t used = 0;
    if (geas_wire_encode_value(&seven, at, 64, &used) != GEAS_OK) return -1;
    at += used;
    out_le(&at, 0, 8);              /* join_step, ncalls */
    return (int)(at - buf);
}

static void test_plain_bytes(const char* dsn) {
    clock_set(1000);
    g_park_dsn = dsn;
    atomic_store(&g_parked, 0);
    GeasRuntime* rt = lane_runtime(1);
    CHECK(rt && geas_register_contract(rt, &wait_desc) == GEAS_OK, "WaitOne registers");
    if (!rt) return;
    GeasContract* c = lane_sign(rt, "WaitOne");
    CHECK(c && settle(c) == GEAS_COURSE_WAITING, "the course waits");
    CHECK(c && geas_instance_park(c, dsn, "plain") == GEAS_OK, "parked");
    geas_runtime_shutdown(rt);
    uint8_t want[128];
    int want_len = expected_blob(want);
    int len = 0;
    uint8_t* got = flow_read(dsn, "plain", &len);
    CHECK(got && len == want_len && memcmp(got, want, (size_t)len) == 0,
          "a course with no fork writes version 5, byte for byte");
    free(got);
}

int main(void) {
    g_shared = mmap(NULL, sizeof(Shared), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS,
                    -1, 0);
    if (g_shared == MAP_FAILED) {
        fprintf(stderr, "[%s] FAIL: mmap\n", TEST_NAME);
        return 1;
    }
    char dir[] = "/tmp/geas_lanes_park_XXXXXX";
    if (!mkdtemp(dir)) {
        fprintf(stderr, "[%s] FAIL: mkdtemp\n", TEST_NAME);
        return 1;
    }
    char dsn[300];
    snprintf(dsn, sizeof(dsn), "%s/park.db", dir);

    test_plain_bytes(dsn);
    /* Forks next, each from a process with every runtime shut down */
    test_crash_rounds(dsn);
    test_claim(dsn);
    test_amend(dsn);
    test_malformed(dsn);
    test_old_row(dsn);

    unlink(dsn);
    rmdir(dir);
    munmap(g_shared, sizeof(Shared));
    int failures = atomic_load(&g_failures);
    if (failures) {
        fprintf(stderr, "[%s] %d check(s) failed\n", TEST_NAME, failures);
        return 1;
    }
    printf("[%s] ok\n", TEST_NAME);
    return 0;
}
