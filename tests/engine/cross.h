/* What cross_flow's modes share with the rows they read and copy,
 * cross_rows.c */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* The oldest row a store is copied out as: the ten column table */
enum { CROSS_FORMAT_1 = 1, CROSS_BLOB_OLDEST = 2, CROSS_BLOB_NEWEST = 5 };

/* Prints every geas_park row of the file, read by SQLite alone, sorted by
 * key, every column but gen; answers the row count, -1 on a file it cannot
 * read */
int cross_dump_rows(const char* path);

/* Prints the one row under key the same way, or that the store holds none;
 * answers the row count */
int cross_dump_key(const char* path, const char* key);

/* The clock each case stood at when it ended, kept beside the rows so the
 * run that resumes them starts each one near where it was parked */
int cross_clock_write(const char* path, const long long* now, uint32_t n);
int cross_clock_read(const char* path, long long* now, uint32_t n);

/* Writes dst as src with every row brought back to an older spelling: flow
 * blob version 4, 3, or 2, or the ten column table of format 1. A row an
 * older blob cannot spell stays at the oldest version that can. Answers 0,
 * or 1 once it printed why not */
int cross_downgrade(const char* src, const char* dst, int version);

/* The older spelling of one version 5 blob, at most len bytes into out;
 * answers the version it wrote, 0 for a blob it cannot read */
int cross_flow_older(const uint8_t* in, size_t len, int version, uint8_t* out, size_t* out_len);
