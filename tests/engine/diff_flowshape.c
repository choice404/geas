/* diff_flowshape: the random workflow descriptors diff_flow walks. Pledges
 * and signals in any order, subcontracts, within and after on every kind of
 * item, retry with every option on pledges, remedies with their own within
 * and retry, and a contract term. A small share is malformed on purpose, so
 * the registrar's refusals are part of the recorded text */
#include "diff_flow.h"

#include <stdio.h>
#include <string.h>

static uint32_t g_nterms;

/* One or two items an after names: an earlier item or a subcontract, now
 * and then the item itself or one past the table */
static void gen_after(FlowShape* s, GeasTermDesc* t, uint32_t self, int is_sub) {
    if (g_nterms >= FLOW_TERMS || !df_chance(35)) return;
    GeasItemRef* refs = s->after[g_nterms];
    uint32_t n = 1 + df_below(2);
    for (uint32_t i = 0; i < n; i++) {
        int to_sub = s->desc.nsubs > 0 && df_chance(25);
        uint32_t limit = to_sub ? s->desc.nsubs : (is_sub ? s->desc.npledges : self);
        if (limit == 0) return;
        refs[i].kind = to_sub ? GEAS_REF_SUB : GEAS_REF_PLEDGE;
        refs[i].index = df_below(limit);
        if (df_chance(3)) refs[i].index = limit + 1;
    }
    t->after = refs;
    t->nafter = n;
    g_nterms++;
}

static void gen_retry(FlowShape* s, GeasTermDesc* t) {
    if (g_nterms >= FLOW_TERMS || !df_chance(55)) return;
    static const double k_backoff[] = { 0.0, 1.0, 1.5, 2.0, 0.5 };
    t->retry_count = 1 + df_below(3);
    t->retry_every_ms = df_below(4) * 15;
    t->retry_backoff = k_backoff[df_below(df_chance(5) ? 5 : 4)];
    t->retry_cap_ms = df_chance(30) ? 40 : 0;
    uint32_t non = df_below(3);
    for (uint32_t i = 0; i < non; i++) s->retry_on[g_nterms][i] = i;
    t->nretry_on = non;
    t->retry_on = non ? s->retry_on[g_nterms] : NULL;
    g_nterms++;
}

static void gen_within(GeasTermDesc* t) {
    if (df_chance(40)) t->within_ms = 20 + df_below(20) * 10;
}

static void gen_items(FlowShape* s) {
    GeasContractDesc* d = &s->desc;
    d->npledges = 1 + df_below(FLOW_ITEMS);
    for (uint32_t i = 0; i < d->npledges; i++) {
        int is_signal = i > 0 && df_chance(30);
        snprintf(s->item_names[i], sizeof(s->item_names[i]), "%c%u", is_signal ? 's' : 'p', i);
        s->kinds[i] = (uint8_t)(is_signal ? GEAS_KIND_SIGNAL : GEAS_KIND_PLEDGE);
        int32_t sub = d->nsubs > 0 && df_chance(45) ? (int32_t)df_below(d->nsubs) : -1;
        uint32_t nargs = is_signal ? df_below(3) : df_below(2);
        s->pledges[i] = (GeasPledgeDesc){ s->item_names[i], NULL, nargs,
                                          is_signal ? NULL : df_body, sub };
    }
    /* Every subcontract holds at least one item */
    for (uint32_t k = 0; k < d->nsubs; k++) {
        int is_held = 0;
        for (uint32_t i = 0; i < d->npledges; i++) is_held |= s->pledges[i].sub == (int32_t)k;
        if (!is_held) s->pledges[df_below(d->npledges)].sub = (int32_t)k;
    }
    d->pledges = s->pledges;
    d->pledge_kinds = s->kinds;
}

static void gen_item_terms(FlowShape* s) {
    int has_terms = 0;
    for (uint32_t i = 0; i < s->desc.npledges; i++) {
        GeasTermDesc* t = &s->pledge_terms[i];
        if (!df_chance(60)) continue;
        gen_within(t);
        gen_after(s, t, i, 0);
        if (s->kinds[i] == GEAS_KIND_PLEDGE || df_chance(3)) gen_retry(s, t);
        has_terms = 1;
    }
    s->desc.pledge_terms = has_terms ? s->pledge_terms : NULL;
    has_terms = 0;
    for (uint32_t k = 0; k < s->desc.nsubs; k++) {
        if (!df_chance(40)) continue;
        gen_within(&s->sub_terms[k]);
        gen_after(s, &s->sub_terms[k], 0, 1);
        has_terms = 1;
    }
    s->desc.sub_terms = has_terms ? s->sub_terms : NULL;
}

/* Remedies on pledges, taking the Ok value or nothing */
static void gen_remedies(FlowShape* s) {
    uint32_t n = df_chance(75) ? 1 + df_below(FLOW_REMEDIES) : 0;
    uint32_t made = 0;
    for (uint32_t r = 0; r < n; r++) {
        uint32_t target = df_below(s->desc.npledges);
        if (s->kinds[target] != GEAS_KIND_PLEDGE && !df_chance(5)) continue;
        snprintf(s->remedy_names[made], sizeof(s->remedy_names[made]), "r%u", made);
        GeasRemedyDesc* rd = &s->remedies[made];
        *rd = (GeasRemedyDesc){ s->remedy_names[made], NULL, target, df_below(2), df_remedy, { 0 } };
        gen_within(&rd->terms);
        gen_retry(s, &rd->terms);
        made++;
    }
    s->desc.nremedies = made;
    s->desc.remedies = made ? s->remedies : NULL;
}

void df_gen_shape(GeasRuntime* rt, FlowShape* s, uint32_t k) {
    memset(s, 0, sizeof(*s));
    g_nterms = 0;
    snprintf(s->name, sizeof(s->name), "Flow%u", k);
    static const char* const k_sub_names[FLOW_SUBS] = { "SubA", "SubB" };
    GeasContractDesc* d = &s->desc;
    d->name = s->name;
    d->shape_hash = 0x2000 + k;
    d->version = 1;
    d->nsubs = df_below(FLOW_SUBS + 1);
    for (uint32_t i = 0; i < d->nsubs; i++) s->subs[i] = k_sub_names[i];
    d->subs = s->subs;
    gen_items(s);
    gen_item_terms(s);
    gen_remedies(s);
    if (df_chance(30)) d->term_ms = 100 + df_below(8) * 100;
    GeasStatus st = geas_register_contract(rt, d);
    s->is_registered = st == GEAS_OK;
    printf("register %s items %u subs %u remedies %u terms %u term %llu: %d\n", s->name,
           d->npledges, d->nsubs, d->nremedies, g_nterms, (unsigned long long)d->term_ms, st);
}
