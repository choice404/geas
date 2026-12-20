/* The course check cross_flow runs beside its walks, cross_course.c */
#pragma once

#include <geas/geas.h>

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

/* The fork walks, cross_fork.c: the park run leaves one row for each place
 * a fork can be caught, the take run resumes and claims every one; each
 * answers the exit status */
int cross_fork_park(const char* dsn);
int cross_fork_take(const char* dsn);

/* The fork contract's host for the row checks: started over a store,
 * a key resumed and then claimed, each printed, and the end with the rows */
int cross_fork_start(const char* dsn);
GeasStatus cross_fork_take_key(const char* key);
int cross_fork_finish(void);

/* The row checks, cross_forkrow.c: every way a version 6 row does not hold
 * up, written from a good row of the park run and taken by the engine under
 * test; answers the exit status */
int cross_fork_rows(const char* dsn);
