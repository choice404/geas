/* cross_forkrow: version 6 rows that do not hold up, and a few that do,
 * written from the row the fork park run left under lane1, where the first
 * lane is done, the second entered at its step, and the third not started.
 * Each variant goes into the store under a key of its own, read and written
 * by SQLite alone, and the engine under test resumes and then claims every
 * one, so both engines must refuse the same rows with the same status, and
 * stand the same ones back up the same way.
 *
 * The fork section closes the blob: the fork's step, the lane count, and
 * 21 bytes for each lane, its state, step, status, and two wait fields. The
 * together section's eight bytes sit just before it */
#include "cross.h"
#include "cross_flow.h"

#include "sqlite3.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { LANES = 3, LANE_BYTES = 21, FORK_BYTES = 8 + LANES * LANE_BYTES, JOIN_BYTES = 8,
       MAX_BLOB = 1 << 16 };

static const char* const k_source = "lane1";

typedef struct Blob {
    uint8_t bytes[MAX_BLOB];
    size_t len;
} Blob;

static void put_u32(uint8_t* at, uint32_t v) {
    for (int i = 0; i < 4; i++) at[i] = (uint8_t)(v >> (8 * i));
}

static uint32_t get_u32(const uint8_t* at) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v |= (uint32_t)at[i] << (8 * i);
    return v;
}

/* Where the fork section and lane i's bytes start */
static uint8_t* fork_at(Blob* b) {
    return b->bytes + b->len - FORK_BYTES;
}

static uint8_t* lane_at(Blob* b, uint32_t i) {
    return fork_at(b) + 8 + i * LANE_BYTES;
}

/* ---- the variants ---- */

static void drop_tail(Blob* b, size_t n) {
    b->len -= n;
}

/* A together of one call without its outcome, at the fork's own step */
static void add_join(Blob* b) {
    uint8_t* join = fork_at(b) - JOIN_BYTES;
    uint32_t step = get_u32(fork_at(b));
    memmove(join + JOIN_BYTES + 5, join + JOIN_BYTES, FORK_BYTES);
    put_u32(join, step);
    put_u32(join + 4, 1);
    put_u32(join + 8, 0);
    join[12] = 0;
    b->len += 5;
}

static void mutate(Blob* b, int which) {
    switch (which) {
    case 0: lane_at(b, 0)[0] = 6; break;
    case 1: put_u32(lane_at(b, 0) + 5, 1); break;
    case 2: lane_at(b, 0)[0] = 4; break;
    case 3: lane_at(b, 2)[9] = 5; break;
    case 4: lane_at(b, 2)[17] = 4; break;
    case 5: put_u32(fork_at(b), get_u32(fork_at(b)) + 1); break;
    case 6: add_join(b); break;
    case 7: put_u32(fork_at(b) + 4, 0), drop_tail(b, LANES * LANE_BYTES); break;
    case 8: put_u32(fork_at(b), 0); break;
    case 9: drop_tail(b, 1); break;
    case 10: put_u32(fork_at(b) + 4, UINT32_MAX); break;
    case 11: put_u32(fork_at(b) + 4, 2), drop_tail(b, LANE_BYTES); break;
    case 12: put_u32(lane_at(b, 1) + 1, 9); break;
    case 13: put_u32(b->bytes + 4, 7); break;
    case 14: put_u32(b->bytes + 4, 5); break;
    case 15: put_u32(fork_at(b), 0), put_u32(fork_at(b) + 4, 0), drop_tail(b, LANES * LANE_BYTES); break;
    case 16: lane_at(b, 1)[0] = 5; break;
    case 17: put_u32(lane_at(b, 2) + 1, 3); break;
    case 18: lane_at(b, 0)[0] = 4, put_u32(lane_at(b, 0) + 5, 2); break;
    default: lane_at(b, 1)[0] = 1, put_u32(lane_at(b, 1) + 1, 0); break;
    }
}

static const char* const k_names[] = {
    "waiting with no wait step", "status on a done lane", "stopped with no status", "wait due",
    "wait step", "fork off the frame step", "fork beside a together", "no lanes at a step",
    "lanes at no step", "one byte short", "lane count past the bytes", "two lanes for three",
    "lane step past its lane", "version 7", "version 5 with a fork", "version 6 with no fork",
    "lane cut at its step", "idle lane at a step", "stopped lane", "entered lane at step 0",
};
enum { VARIANTS = sizeof(k_names) / sizeof(k_names[0]) };

/* ---- the store ---- */

static int read_flow(sqlite3* db, const char* source, Blob* b) {
    sqlite3_stmt* stmt = NULL;
    const char* sql = "SELECT flow FROM geas_park WHERE pkey = ?";
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_blob(stmt, 1, source, (int)strlen(source), SQLITE_STATIC);
    int is_read = 0;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        int n = sqlite3_column_bytes(stmt, 0);
        if (n > FORK_BYTES + JOIN_BYTES && n < MAX_BLOB - 64) {
            memcpy(b->bytes, sqlite3_column_blob(stmt, 0), (size_t)n);
            b->len = (size_t)n;
            is_read = 1;
        }
    }
    sqlite3_finalize(stmt);
    return is_read;
}

/* The source row under key with its flow column swapped for b */
static int write_variant(sqlite3* db, const char* source, const char* key, const Blob* b) {
    sqlite3_stmt* stmt = NULL;
    const char* sql = "INSERT OR REPLACE INTO geas_park SELECT ?, contract, version, shape_hash, state, "
                      "signed_at, vows, latches, errs, subtxn, ?, gen FROM geas_park WHERE pkey = ?";
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_blob(stmt, 1, key, (int)strlen(key), SQLITE_TRANSIENT);
    sqlite3_bind_blob(stmt, 2, b->bytes, (int)b->len, SQLITE_TRANSIENT);
    sqlite3_bind_blob(stmt, 3, source, (int)strlen(source), SQLITE_STATIC);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

/* count variants of the row under source, variant i under prefix and i,
 * each the source with mutate applied, or with lane_mutate applied to its
 * fork section when mutate is NULL */
static int write_rows(const char* dsn, const char* source, const char* prefix, int count,
                      void (*mutate)(Blob*, int), CrossForkMutate lane_mutate) {
    sqlite3* db = NULL;
    static Blob from;
    static Blob b;
    if (sqlite3_open(dsn, &db) != SQLITE_OK || !read_flow(db, source, &from)) {
        printf("fork rows: no %s row in %s\n", source, dsn);
        sqlite3_close(db);
        return 0;
    }
    int is_written = 1;
    for (int i = 0; i < count && is_written; i++) {
        char key[16];
        snprintf(key, sizeof(key), "%s%02d", prefix, i);
        b = from;
        if (mutate) mutate(&b, i);
        else lane_mutate(fork_at(&b), i);
        is_written = write_variant(db, source, key, &b);
    }
    sqlite3_close(db);
    return is_written;
}

int cross_fork_write_rows(const char* dsn, const char* source, const char* prefix, int count,
                          CrossForkMutate mutate) {
    return write_rows(dsn, source, prefix, count, NULL, mutate);
}

static int write_variants(const char* dsn) {
    return write_rows(dsn, k_source, "bad", VARIANTS, mutate, NULL);
}

int cross_fork_rows(const char* dsn) {
    if (!write_variants(dsn)) return 1;
    if (!cross_fork_start(dsn)) return 2;
    for (int i = 0; i < VARIANTS; i++) {
        char key[16];
        snprintf(key, sizeof(key), "bad%02d", i);
        printf("variant %s %s\n", key, k_names[i]);
        cross_fork_take_key(key);
    }
    return cross_fork_finish();
}
