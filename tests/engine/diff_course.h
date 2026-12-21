/* What the course walks share: the shapes, diff_courseshape.c and
 * diff_courseamend.c, the course function and the bodies behind them,
 * diff_coursefn.c, the host a walk runs on, diff_coursehost.c, and the ops a
 * walk draws from, diff_coursewalk.c and diff_coursepark.c. diff_course and
 * cross_flow both link them */
#pragma once

#include <geas/geas.h>

#include <stdint.h>

enum { DC_ITEMS = 8, DC_SUBS = 2, DC_REMEDIES = 3, DC_VOWS = 3, DC_STEPS = 9,
       DC_STEP_SLOTS = 4, DC_PARTS = 3, DC_TERMS = 14, DC_BOUND = 48 };

/* What one step of a course does */
enum { DC_CALL = 0, DC_TOGETHER, DC_SELECT, DC_SLEEP, DC_AWAIT, DC_LOOP, DC_NOW, DC_HALT,
       DC_FAULT, DC_FORK, DC_STEP_KINDS };

/* What a step answers when the course goes on to the next one */
enum { DC_ADVANCE = 100 };

/* One step: a call of item, a together over parts, a select over arms, a
 * sleep of ms, an await of item with or without a within of ms, a loop back
 * to target at most times, a stop on status, or a fork of nparts lanes
 * whose step counts are parts, their steps the ones that follow it */
typedef struct CourseStep {
    uint8_t kind;
    uint8_t is_question;
    uint8_t has_within;
    uint8_t nparts;
    uint32_t item;
    int64_t ms;
    uint32_t parts[DC_PARTS];
    uint8_t is_timeout[DC_PARTS];
    int64_t part_ms[DC_PARTS];
    uint32_t target;
    uint32_t times;
    uint32_t status;
} CourseStep;

/* The tables of one amends block */
typedef struct CourseAmend {
    char old_vow_names[DC_VOWS][12];
    char old_item_names[DC_ITEMS][12];
    char old_remedy_names[DC_REMEDIES][12];
    const char* old_vows[DC_VOWS];
    const char* old_items[DC_ITEMS];
    const char* old_subs[DC_SUBS];
    const char* old_remedies[DC_REMEDIES];
    int32_t vow_map[DC_VOWS];
    int32_t item_map[DC_ITEMS];
    int32_t sub_map[DC_SUBS];
    int32_t remedy_map[DC_REMEDIES];
    GeasAmendLatch latches[DC_ITEMS];
    GeasAmendDesc blocks[2];
    /* What vows_fn does: 0 fills, 1 answers a status, 2 writes another
     * type, 3 leaves the slots empty */
    int vows_mode;
} CourseAmend;

typedef struct CourseShape {
    char name[16];
    char item_names[DC_ITEMS][12];
    char remedy_names[DC_REMEDIES][12];
    char vow_names[DC_VOWS][12];
    GeasPledgeDesc pledges[DC_ITEMS];
    uint8_t kinds[DC_ITEMS];
    GeasTermDesc pledge_terms[DC_ITEMS];
    GeasTermDesc sub_terms[DC_SUBS];
    GeasItemRef after[DC_TERMS][2];
    uint32_t retry_on[DC_TERMS][2];
    uint32_t nterms;
    GeasRemedyDesc remedies[DC_REMEDIES];
    const char* subs[DC_SUBS];
    uint8_t sub_flags[DC_SUBS];
    GeasVowDesc vows[DC_VOWS];
    CourseStep steps[DC_STEPS];
    uint32_t nsteps;
    /* The fork's step plus one, 0 for a course with none, and for each
     * step the lane it belongs to plus one, 0 for the course's own */
    uint32_t fork_at;
    uint8_t lane_of[DC_STEPS];
    CourseAmend amend;
    GeasContractDesc desc;
    int is_registered;
} CourseShape;

/* ---- the generator, diff_coursehost.c ---- */

void dc_seed(uint64_t seed);
uint32_t dc_below(uint32_t n);
int dc_chance(uint32_t percent);

/* ---- the shapes, diff_courseshape.c and diff_courseamend.c ---- */

/* Fills shape k under prefix, with a course unless has_course is 0, and
 * leaves it unregistered */
void dc_gen_shape(CourseShape* s, const char* prefix, uint32_t k, int has_course);

/* The subcontract a new item joins, -1 for none */
int32_t dc_draw_sub(const CourseShape* s, int is_signal);

/* Draws the terms and the remedies of a shape whose items stand */
void dc_gen_terms(CourseShape* s);
void dc_gen_remedies(CourseShape* s);

/* Draws a course of its own for a shape whose items stand */
void dc_gen_course(CourseShape* s, uint64_t hash);

/* Fills next as version 2 of prior with one amends block that names it */
void dc_gen_amended(CourseShape* next, const CourseShape* prior, uint32_t k);

/* Registers a shape and prints what the registrar answered */
void dc_register(GeasRuntime* rt, CourseShape* s);

/* ---- the course function and the bodies, diff_coursefn.c ---- */

/* The thunks of a shape: the course function and the vows function bound
 * to it, and the body of item i and of remedy r */
GeasCourseFn dc_bind_course(const CourseShape* s);
GeasAmendVowsFn dc_bind_vows(const CourseShape* s);
GeasPledgeFn dc_body(uint32_t i);
GeasPledgeFn dc_remedy(uint32_t r);

/* How the bodies answer from now on, drawn afresh */
void dc_rescript(void);
void dc_script_ok(void);

/* Every pledge's next run fails by a status, so a call with a retry goes
 * to its retry wait */
void dc_script_fail_once(void);
void dc_print_scripts(const CourseShape* s);

/* A call made once from inside the followed instance's next retry or remedy
 * wait, pledge body, remedy body, course step, lane step, or pledge body a
 * lane called */
enum { DC_AT_NONE = 0, DC_AT_SLEEP, DC_AT_BODY, DC_AT_REMEDY, DC_AT_STEP, DC_AT_LANE,
       DC_AT_LANE_BODY, DC_AT_PLACES };
enum { DC_DO_PARK = 0, DC_DO_RELEASE, DC_DO_BREAK, DC_DO_CANCEL, DC_DO_INFO, DC_DO_MISUSE,
       DC_DO_ARM, DC_DO_WAYS };
void dc_inside(int where, int what, const char* dsn, const char* key);
int dc_inside_pending(void);
void dc_inside_fire(int where, GeasContract* c);

void dc_print_value(const GeasValue* v);

/* The index a shape's thunks are bound under, and the shape at an index */
uint32_t dc_bind_index(const CourseShape* s);
const CourseShape* dc_bound(uint32_t k);

/* ---- the lanes of a fork, diff_courselane.c ---- */

/* The function of lane j of a shape's fork */
GeasCourseFn dc_bind_lane(const CourseShape* s, uint32_t j);

/* The fork step of the course function: polls the fork and answers what
 * the course does next, DC_ADVANCE with next past every lane's steps */
uint32_t dc_step_fork(const CourseShape* s, void* ctx, GeasCourseFrame* f, const CourseStep* p,
                      uint32_t* next);

/* Prints every lane of c's fork in flight, or the status the read answers */
void dc_print_lanes(GeasContract* c);

/* Whether a lane's call is under way, so its body counts as a lane's */
int dc_lane_calling(void);

/* ---- the scripted lane waits, diff_courselanewait.c ---- */

struct CourseHost;

/* Registers the contract whose lanes wait, and runs every scripted walk of
 * it on h, parking under dsn. ops runs one script on the handle c, NULL
 * before its first sign or take, and answers the handle it leaves, NULL
 * once let go; close prints and lets go what is left. An op is a signal,
 * r, g, or s, a clock step of 1 to 9 tens with a runtime tick, n a sign,
 * p a park, R a resume and C a claim of key on a fresh handle, k the row
 * printed, b a break, x a cancel request, a an autopark armed, e a
 * release, and i the course and its lanes printed */
void dc_lane_wait_register(GeasRuntime* rt);
void dc_lane_wait_walks(struct CourseHost* h, const char* dsn);
GeasContract* dc_lane_wait_ops(struct CourseHost* h, GeasContract* c, const char* dsn,
                               const char* key, const char* ops);
void dc_lane_wait_close(struct CourseHost* h, GeasContract* c);

/* ---- the host, diff_coursehost.c ---- */

/* One runtime with one worker on the walk's clock and event hook, and the
 * instance its pool is drained through */
typedef struct CourseHost {
    GeasRuntime* rt;
    GeasContract* drain;
} CourseHost;

/* Starts the runtime; the caller registers its shapes and calls dc_ready */
int dc_start(CourseHost* h);
int dc_ready(CourseHost* h);
void dc_stop(CourseHost* h);

long long dc_now(void);
void dc_clock_set(long long ms);
void dc_clock_move(long long ms);

/* Counts one thing a pool task did, so a settle sees the pool at work */
void dc_note(void);

/* The instance whose events print as beside, 2, where every other
 * instance prints 1 */
void dc_beside(GeasContract* beside);

/* The instance a body, a remedy, or a course step last ran on, which is
 * the one a retry wait fires its armed call on, and the free that makes
 * the host forget it */
void dc_seen(GeasContract* c);
void dc_forget(GeasContract* c);

/* Returns once nothing runs on the host's pool and c's course, when c is
 * not NULL, is not running */
void dc_settle(CourseHost* h, GeasContract* c);

/* ---- the ops, diff_coursewalk.c ---- */

typedef struct CourseWalk {
    CourseHost* host;
    /* The handle the walk drives, NULL once nothing is left to drive */
    GeasContract* c;
    const CourseShape* s;
    const char* dsn;
    char key[24];
    /* Set before the sign, a park is armed for the first retry wait */
    int is_wait_park;
    int is_armed;
} CourseWalk;

void dc_op_info(CourseWalk* w);
void dc_op_lane_sizes(CourseWalk* w);
void dc_op_partial(CourseWalk* w);
void dc_op_signal(CourseWalk* w);
void dc_op_fulfill(CourseWalk* w);
void dc_op_clock(CourseWalk* w);
void dc_op_cancel(CourseWalk* w);
void dc_op_break(CourseWalk* w);
void dc_op_inside(CourseWalk* w, int with_park);

/* Signs the walk's shape, now and then with a vow of the host's, and
 * settles; answers the status */
GeasStatus dc_sign(CourseWalk* w, uint32_t n, const char* label);

/* Up to max_ops draws over the plain ops */
void dc_walk(CourseWalk* w, uint32_t max_ops);

/* Every signal delivered and the clock moved on, round after round, until
 * the course rests at an end or the rounds run out */
void dc_drive(CourseWalk* w, uint32_t rounds);

/* The last reads, the break, and the free */
void dc_close(CourseWalk* w);

/* ---- the park ops, diff_coursepark.c ---- */

/* Prints the row under the walk's key as the store holds it */
void dc_row(const CourseWalk* w);

/* Reads the row under the walk's key into a fresh handle on host, by
 * resume, its value spelling, or claim, with a right, absent, or wrong
 * expected hash, and settles it */
GeasStatus dc_take(CourseWalk* w, CourseHost* host, const CourseShape* as, int is_claim,
                   GeasContract** out);

/* Up to max_ops draws over the plain ops and the park ops */
void dc_park_walk(CourseWalk* w, uint32_t max_ops);

/* How a walk that parks ends: the hand off, an armed autopark and a
 * release, an armed autopark cleared before the break so its last row
 * stands, a park from inside a retry wait, a park and a break, a break
 * alone, or a park and then another from inside the remedy pass of the
 * closing break */
enum { DC_END_HANDOFF = 0, DC_END_ARMED_RELEASE, DC_END_ARMED_CLEAR, DC_END_WAIT_PARK,
       DC_END_PARK_BREAK, DC_END_BREAK, DC_END_PASS_PARK, DC_END_WAYS };
void dc_end(CourseWalk* w, uint32_t how);
