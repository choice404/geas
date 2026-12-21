/* What stress_course and its fork share, stress_lanes.c: the items of the
 * stress contract, the fork its course polls at step 2, and the reads that
 * hold the fork's lanes to their rules */
#pragma once

#include <geas/geas.h>

#include <stdint.h>

enum { P0 = 0, P1, P2, SIG, P4, P5, P6, P7, P8, NITEMS };

/* The fork's step and the course's last step */
enum { SL_FORK_STEP = 2, SL_LAST_STEP = 9 };

/* Counts a failed rule, the stress gate's own CHECK */
void sl_fail(const char* what, const char* file, int line);

#define SL_CHECK(cond, what) do { \
    if (!(cond)) sl_fail(what, __FILE__, __LINE__); \
} while (0)

/* The fork step: polls the three lanes and answers 0 for the course to go
 * on, or what the course answers */
uint32_t sl_fork(void* ctx, GeasCourseFrame* f);

/* Every lane of c's fork read and held to the lane states, the steps its
 * lane owns, a status only on a stopped lane, and a waiting lane only at a
 * wait of its own */
void sl_read_lanes(GeasContract* c);

/* Once the pool drained: no lane is inside its function anywhere, an
 * instance never claimed has no lane left idle or entered, and the closing
 * break left no lane waiting */
void sl_check_settled(GeasContract* c, int is_claimed);

/* What the lanes did, for the gate's last line */
void sl_print(void);
