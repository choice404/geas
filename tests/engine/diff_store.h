/* The store differential: one host over the public store surface, run once
 * against each engine, whose text output must match byte for byte. Every
 * random choice comes from one seeded generator, so a run is a fixed walk
 * over a fixed set of files */
#ifndef GEAS_DIFF_STORE_H
#define GEAS_DIFF_STORE_H

#include <geas/geas.h>
#include <geas/geas_store.h>

#include <stdint.h>
#include <stdio.h>

/* The seeded generator, xorshift64* */
uint64_t ds_next(void);
uint32_t ds_below(uint32_t n);
int ds_chance(uint32_t percent);

/* The scratch arena every read lands in, freed whole by ds_scratch_reset.
 * ds_alloc_limited refuses past a byte budget, the read then answering
 * GEAS_ERR_OOM */
GeasStoreAlloc ds_alloc(void);
GeasStoreAlloc ds_alloc_limited(uint64_t budget);
void ds_scratch_reset(void);

/* A path under the run's directory, valid until the next call */
const char* ds_path(const char* name);

/* Scalar values, and a random one of a scalar tag */
GeasValue ds_int(int64_t i);
GeasValue ds_str(const char* s);
GeasValue ds_scalar(uint32_t ty);

/* The rows a query landed, every field typed and every byte in hex */
void ds_print_rows(const char* label, const GeasValue* rows);
void ds_print_field(const GeasValue* f);

/* The recording backend: SQLite underneath, every entry printed with the
 * SQL text or the key it saw. ds_rec_backend is the full table,
 * ds_thin_backend the park entries alone */
const GeasStoreBackend* ds_rec_backend(void);
const GeasStoreBackend* ds_thin_backend(void);

/* The instance store calls over a schema signed with a dsn through the
 * recording backend, diff_storeinst.c */
void ds_instance_run(GeasRuntime* rt, uint32_t cases);

#endif
