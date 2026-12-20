/* diff_courseamend: version 2 of a course shape, with the amends block that
 * resumes a row version 1 parked. Items are kept, dropped, moved, and
 * added, the added ones seeded pending, fulfilled, or broken; subcontracts
 * and remedies map onto a fresh draw or drop; vows carry, drop, change
 * type, or arrive new, with a default, through vows_fn, or not at all; and
 * the course stays as it was with its steps renamed through the item map,
 * stays with another slot count, changes with restart_course or without,
 * goes away, or arrives on a contract that had none. A small share names
 * another course hash or another shape hash than version 1 carried, so the
 * refusals are walked beside the resumes */
#include "diff_course.h"

#include <stdio.h>
#include <string.h>

static GeasValue int_val(int64_t i) {
    GeasValue v;
    memset(&v, 0, sizeof(v));
    v.ty = GEAS_TY_INT;
    v.as.i = i;
    return v;
}

/* Maps nold entries onto nnew places, each kept with the chance given and
 * no place taken twice, the places in a drawn order */
static void gen_map(int32_t* map, uint32_t nold, uint32_t nnew, uint32_t keep) {
    uint32_t places[DC_ITEMS];
    for (uint32_t j = 0; j < nnew; j++) places[j] = j;
    for (uint32_t j = nnew; j > 1 && dc_chance(40); j--) {
        uint32_t other = dc_below(j);
        uint32_t held = places[j - 1];
        places[j - 1] = places[other];
        places[other] = held;
    }
    uint32_t used = 0;
    for (uint32_t i = 0; i < nold; i++) {
        map[i] = used < nnew && dc_chance(keep) ? (int32_t)places[used++] : -1;
    }
}

/* ---- items ---- */

static void put_item(CourseShape* next, uint32_t j, const char* name, uint8_t kind, uint32_t nargs) {
    snprintf(next->item_names[j], sizeof(next->item_names[j]), "%s", name);
    next->kinds[j] = kind;
    int32_t sub = dc_draw_sub(next, kind == GEAS_KIND_SIGNAL);
    next->pledges[j] = (GeasPledgeDesc){ next->item_names[j], NULL, nargs,
                                         kind == GEAS_KIND_SIGNAL ? NULL : dc_body(j), sub };
}

/* The kept items in the places the map gave them, every other place a new
 * item, with one more pledge when none was left */
static void gen_items(CourseShape* next, const CourseShape* prior) {
    CourseAmend* a = &next->amend;
    uint32_t nold = prior->desc.npledges;
    uint32_t nnew = nold - dc_below(2) + dc_below(3);
    if (nnew < 2) nnew = 2;
    if (nnew > DC_ITEMS) nnew = DC_ITEMS;
    gen_map(a->item_map, nold, nnew, 85);
    uint8_t is_placed[DC_ITEMS] = { 0 };
    for (uint32_t i = 0; i < nold; i++) {
        if (a->item_map[i] < 0) continue;
        uint32_t j = (uint32_t)a->item_map[i];
        put_item(next, j, prior->item_names[i], prior->kinds[i], prior->pledges[i].nargs);
        is_placed[j] = 1;
    }
    int has_pledge = 0;
    for (uint32_t j = 0; j < nnew; j++) {
        char name[12];
        int is_signal = has_pledge && dc_chance(35);
        snprintf(name, sizeof(name), "%c%un", is_signal ? 's' : 'p', j);
        if (!is_placed[j]) put_item(next, j, name, is_signal ? GEAS_KIND_SIGNAL : GEAS_KIND_PLEDGE, is_signal ? dc_below(2) : dc_below(2));
        has_pledge |= next->kinds[j] == GEAS_KIND_PLEDGE;
        if (is_placed[j] || !dc_chance(50)) continue;
        a->latches[a->blocks[0].nlatches++] = (GeasAmendLatch){ j, dc_below(3) };
    }
    /* A course calls a pledge, so one always stands */
    if (!has_pledge && next->kinds[0] == GEAS_KIND_SIGNAL) {
        next->kinds[0] = GEAS_KIND_PLEDGE;
        next->pledges[0].fn = dc_body(0);
        next->pledges[0].nargs = next->pledges[0].nargs > 1 ? 1 : next->pledges[0].nargs;
    }
    next->desc.npledges = nnew;
    next->desc.pledges = next->pledges;
    next->desc.pledge_kinds = next->kinds;
}

/* ---- vows ---- */

/* Carried vows keep their type, a few change it; a new vow carries a
 * default or waits for vows_fn */
static void gen_vows(CourseShape* next, const CourseShape* prior) {
    CourseAmend* a = &next->amend;
    uint32_t nold = prior->desc.nvows;
    uint32_t nnew = nold + dc_below(2);
    if (nnew > DC_VOWS) nnew = DC_VOWS;
    gen_map(a->vow_map, nold, nnew, 75);
    int needs_fn = 0;
    for (uint32_t j = 0; j < nnew; j++) {
        snprintf(next->vow_names[j], sizeof(next->vow_names[j]), "w%u", j);
        int has_default = dc_chance(50);
        next->vows[j] = (GeasVowDesc){ next->vow_names[j], GEAS_TY_INT, (uint32_t)has_default,
                                       int_val(500 + (int64_t)j) };
        if (!has_default) next->vows[j].default_value = int_val(0);
    }
    for (uint32_t i = 0; i < nold; i++) {
        if (a->vow_map[i] < 0) continue;
        GeasVowDesc* v = &next->vows[a->vow_map[i]];
        v->ty = dc_chance(6) ? GEAS_TY_BOOL : prior->vows[i].ty;
        v->has_default = 0;
    }
    for (uint32_t j = 0; j < nnew; j++) {
        int is_carried = 0;
        for (uint32_t i = 0; i < nold; i++) is_carried |= a->vow_map[i] == (int32_t)j;
        needs_fn |= !is_carried && !next->vows[j].has_default;
    }
    next->desc.nvows = nnew;
    next->desc.vows = nnew ? next->vows : NULL;
    uint32_t mode = dc_below(100);
    a->vows_mode = mode < 85 ? 0 : mode < 90 ? 1 : mode < 95 ? 2 : 3;
    if ((needs_fn && !dc_chance(5)) || dc_chance(25)) a->blocks[0].vows_fn = dc_bind_vows(next);
}

/* ---- the course ---- */

/* The prior course with every item renamed through the map; a step whose
 * item was dropped names whatever stands at that index now */
static void keep_course(CourseShape* next, const CourseShape* prior) {
    const int32_t* map = next->amend.item_map;
    next->nsteps = prior->nsteps;
    next->fork_at = prior->fork_at;
    memcpy(next->lane_of, prior->lane_of, sizeof(next->lane_of));
    for (uint32_t k = 0; k < prior->nsteps; k++) {
        CourseStep* st = &next->steps[k];
        *st = prior->steps[k];
        /* A fork's parts are its lanes' step counts, no items */
        if (st->kind == DC_FORK) continue;
        if (st->item < prior->desc.npledges && map[st->item] >= 0) st->item = (uint32_t)map[st->item];
        for (uint32_t i = 0; i < DC_PARTS; i++) {
            if (st->parts[i] < prior->desc.npledges && map[st->parts[i]] >= 0) st->parts[i] = (uint32_t)map[st->parts[i]];
        }
    }
    next->desc.course_fn = dc_bind_course(next);
    next->desc.course_nslots = prior->desc.course_nslots + (dc_chance(6) ? DC_STEP_SLOTS : 0);
    next->desc.course_hash = prior->desc.course_hash;
}

static void gen_course(CourseShape* next, const CourseShape* prior) {
    GeasAmendDesc* b = &next->amend.blocks[0];
    uint64_t fresh = prior->desc.course_hash + 0xA0000;
    uint32_t pick = dc_below(100);
    if (!prior->desc.course_fn) {
        if (pick < 60) dc_gen_course(next, 0xCA000 + next->desc.shape_hash);
        b->restart_course = dc_chance(50);
    } else if (pick < 55) {
        keep_course(next, prior);
        b->restart_course = dc_chance(15);
    } else if (pick < 80) {
        dc_gen_course(next, fresh);
        b->restart_course = 1;
    } else if (pick < 88) {
        dc_gen_course(next, fresh);
    }
    b->from_course_hash = prior->desc.course_hash + (dc_chance(6) ? 1 : 0);
}

/* ---- the block ---- */

static void name_old(CourseShape* next, const CourseShape* prior) {
    CourseAmend* a = &next->amend;
    GeasAmendDesc* b = &a->blocks[0];
    for (uint32_t i = 0; i < prior->desc.nvows; i++) {
        snprintf(a->old_vow_names[i], sizeof(a->old_vow_names[i]), "%s", prior->vow_names[i]);
        a->old_vows[i] = a->old_vow_names[i];
    }
    for (uint32_t i = 0; i < prior->desc.npledges; i++) {
        snprintf(a->old_item_names[i], sizeof(a->old_item_names[i]), "%s", prior->item_names[i]);
        a->old_items[i] = a->old_item_names[i];
    }
    for (uint32_t i = 0; i < prior->desc.nsubs; i++) a->old_subs[i] = prior->subs[i];
    for (uint32_t i = 0; i < prior->desc.nremedies; i++) {
        snprintf(a->old_remedy_names[i], sizeof(a->old_remedy_names[i]), "%s", prior->remedy_names[i]);
        a->old_remedies[i] = a->old_remedy_names[i];
    }
    b->nold_vows = prior->desc.nvows;
    b->old_vows = a->old_vows;
    b->nold_items = prior->desc.npledges;
    b->old_items = a->old_items;
    b->nold_subs = prior->desc.nsubs;
    b->old_subs = a->old_subs;
    b->nold_remedies = prior->desc.nremedies;
    b->old_remedies = a->old_remedies;
    b->vow_map = a->vow_map;
    b->item_map = a->item_map;
    b->sub_map = a->sub_map;
    b->remedy_map = a->remedy_map;
    b->latches = a->latches;
}

void dc_gen_amended(CourseShape* next, const CourseShape* prior, uint32_t k) {
    static const char* const k_sub_names[DC_SUBS] = { "SubA", "SubC" };
    memset(next, 0, sizeof(*next));
    snprintf(next->name, sizeof(next->name), "%s", prior->name);
    GeasContractDesc* d = &next->desc;
    GeasAmendDesc* b = &next->amend.blocks[0];
    d->name = next->name;
    d->shape_hash = prior->desc.shape_hash + 0x100000 + k;
    d->version = 2;
    d->nsubs = dc_below(DC_SUBS + 1);
    for (uint32_t i = 0; i < d->nsubs; i++) {
        next->subs[i] = k_sub_names[i];
        next->sub_flags[i] = dc_chance(35) ? GEAS_SUB_TRANSACTIONAL : 0;
    }
    d->subs = next->subs;
    d->sub_flags = next->sub_flags;
    gen_map(next->amend.sub_map, prior->desc.nsubs, d->nsubs, 80);
    gen_items(next, prior);
    dc_gen_terms(next);
    dc_gen_remedies(next);
    gen_map(next->amend.remedy_map, prior->desc.nremedies, d->nremedies, 75);
    gen_vows(next, prior);
    d->term_ms = dc_chance(70) ? prior->desc.term_ms : 400 + dc_below(6) * 100;
    gen_course(next, prior);
    name_old(next, prior);
    b->from_version = prior->desc.version;
    b->from_shape_hash = prior->desc.shape_hash + (dc_chance(5) ? 7 : 0);
    /* A second block for a version nothing parks under rides beside it */
    next->amend.blocks[1] = *b;
    next->amend.blocks[1].from_version = 7;
    d->namends = dc_chance(30) ? 2 : 1;
    d->amends = next->amend.blocks;
}
