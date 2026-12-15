/* What diff_core shares with its store backed walk, diff_coretxn.c */
#pragma once

#include <geas/geas.h>

#include <stdint.h>

/* The runtime the walk signs on */
GeasRuntime* dc_runtime(void);

/* Registers the store backed shapes, their files under dir, before the
 * freeze, and runs cases of them after the host driven walk */
void dct_register(const char* dir, uint64_t seed);
void dct_run(uint32_t cases);
