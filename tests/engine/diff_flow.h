/* What diff_flow's walk shares with its descriptors, diff_flowshape.c */
#pragma once

#include <geas/geas.h>

#include <stdint.h>

enum { FLOW_SHAPES = 10, FLOW_ITEMS = 7, FLOW_SUBS = 2, FLOW_REMEDIES = 3, FLOW_TERMS = 12 };

typedef struct FlowShape {
    char name[16];
    char item_names[FLOW_ITEMS][12];
    char remedy_names[FLOW_REMEDIES][12];
    GeasPledgeDesc pledges[FLOW_ITEMS];
    uint8_t kinds[FLOW_ITEMS];
    GeasTermDesc pledge_terms[FLOW_ITEMS];
    GeasTermDesc sub_terms[FLOW_SUBS];
    GeasItemRef after[FLOW_TERMS][2];
    uint32_t retry_on[FLOW_TERMS][2];
    GeasRemedyDesc remedies[FLOW_REMEDIES];
    const char* subs[FLOW_SUBS];
    GeasContractDesc desc;
    int is_registered;
} FlowShape;

uint32_t df_below(uint32_t n);
int df_chance(uint32_t percent);

/* The thunks every descriptor names */
GeasStatus df_body(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out);
GeasStatus df_remedy(void* ctx, const GeasValue* args, size_t nargs, GeasValue* out);

/* Fills and registers shape k, printing what it registered */
void df_gen_shape(GeasRuntime* rt, FlowShape* s, uint32_t k);
