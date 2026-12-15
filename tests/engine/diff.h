/* The engine differential: one host over the public ABI alone, run once
 * against each engine, whose text output must match byte for byte. Every
 * random choice comes from one seeded generator, so a run is a fixed walk */
#ifndef GEAS_DIFF_H
#define GEAS_DIFF_H

#include <geas/geas.h>
#include <geas/geas_wire.h>

#include <stdint.h>
#include <stdio.h>

/* The seeded generator, xorshift64* */
uint64_t diff_next(void);
uint32_t diff_below(uint32_t n);
int diff_chance(uint32_t percent);

/* Plain heap the run keeps until the runtime is shut down, since a
 * registered descriptor points into it */
void* diff_keep(size_t n);
void diff_release_all(void);

/* The instance every generated value lives on */
GeasContract* diff_arena(void);

/* One random value, at most depth levels below the top, one random scalar
 * of a tag, and a small fault put into a value already built */
GeasValue diff_value(uint32_t depth);
GeasValue diff_scalar(uint32_t ty);
void diff_mutate(GeasValue* v);

/* The render of v, sized and written, with the status on failure */
void diff_print_render(const char* label, const GeasValue* v);

/* The contracts with random type tables: conform through vows, and the slot
 * types the registrar checks. diff_types.c */
void diff_types_run(GeasRuntime* rt, uint32_t cases);
void diff_slots_run(GeasRuntime* rt, uint32_t cases);

#endif
