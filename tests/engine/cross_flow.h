/* The course check cross_flow runs beside its walks, cross_course.c */
#pragma once

/* Signs the course contract, waits for it to suspend, parks it, and lets
 * it go; answers 0 when the store holds its one row */
int cross_course_park(const char* dsn);

/* Resumes the row, then claims it, each held to the status expected, the
 * store holding the row afterwards; answers 0 when all of it held */
int cross_course_take(const char* dsn, int expect);
