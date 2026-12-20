/* The course check cross_flow runs beside its walks, cross_course.c */
#pragma once

#include <stdint.h>

/* Signs the course contract, waits for it to suspend, parks it, and lets
 * it go; answers 0 when the store holds its one row */
int cross_course_park(const char* dsn);

/* Resumes the row, then claims it, each held to GEAS_OK, the store holding
 * the row afterwards; answers 0 when all of it held */
int cross_course_take(const char* dsn);

/* The course and amend walks cross_flow runs beside its own, cross_walks.c:
 * one park or resume run of a mode over a store; answers the exit status */
int cross_walks(const char* mode, const char* dsn, uint32_t cases, uint64_t seed);
