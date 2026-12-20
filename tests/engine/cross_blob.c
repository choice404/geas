/* cross_blob: a version 5 workflow blob spelled the way an older runtime
 * wrote it, by the layout docs/abi.md gives under The park row. Version 4
 * has the same bytes with a not yet eligible stamp written as a negative
 * number, version 3 ends before the course byte, and version 2 has no
 * retry attempts and no retry due time on a pledge. A blob whose course
 * frame or saved retry an older version has no field for stays at the
 * oldest version that carries it. The values inside are walked by the wire
 * codec's layout, read here and never through the runtime */
#include "cross.h"

#include <geas/geas_abi.h>

#include <string.h>

enum { MAX_PLEDGES = 64, MAX_DEPTH = 256 };

typedef struct Cursor {
    const uint8_t* buf;
    size_t len;
    size_t off;
    int is_bad;
} Cursor;

/* Where the fields an older spelling changes sit in a version 5 blob */
typedef struct FlowMap {
    uint32_t npledges;
    size_t stamp_at[MAX_PLEDGES];
    size_t retry_at[MAX_PLEDGES];
    uint32_t nsubs;
    size_t subs_at;
    size_t tail_at;
    int has_retry;
    int has_course;
} FlowMap;

static void skip(Cursor* c, uint64_t n) {
    if (c->is_bad || n > c->len - c->off) c->is_bad = 1;
    else c->off += (size_t)n;
}

static uint64_t take(Cursor* c, size_t width) {
    uint64_t v = 0;
    if (c->is_bad || width > c->len - c->off) {
        c->is_bad = 1;
        return 0;
    }
    for (size_t i = 0; i < width; i++) v |= (uint64_t)c->buf[c->off + i] << (8 * i);
    c->off += width;
    return v;
}

static void skip_value(Cursor* c, int depth);

static void skip_values(Cursor* c, uint64_t count, int depth) {
    for (uint64_t i = 0; i < count && !c->is_bad; i++) skip_value(c, depth);
}

/* One wire value: the head, then the body its type gives */
static void skip_value(Cursor* c, int depth) {
    uint32_t ty = (uint32_t)take(c, 4);
    uint32_t tag = (uint32_t)take(c, 4);
    if (c->is_bad || depth > MAX_DEPTH) {
        c->is_bad = 1;
        return;
    }
    switch (ty) {
    case GEAS_TY_UNIT: return;
    case GEAS_TY_INT: case GEAS_TY_UINT: case GEAS_TY_FLOAT: skip(c, 8); return;
    case GEAS_TY_BOOL: case GEAS_TY_BYTE: skip(c, 1); return;
    case GEAS_TY_CHAR: skip(c, 4); return;
    case GEAS_TY_STRING: case GEAS_TY_BYTES: skip(c, take(c, 8)); return;
    case GEAS_TY_LIST: case GEAS_TY_MAP: {
        uint64_t count = take(c, 8);
        skip(c, 4);
        skip_values(c, count, depth + 1);
        return;
    }
    case GEAS_TY_TUPLE: case GEAS_TY_RECORD: case GEAS_TY_SUM:
        skip_values(c, take(c, 8), depth + 1);
        return;
    case GEAS_TY_OPTION: if (tag == 1) skip_value(c, depth + 1); return;
    case GEAS_TY_RESULT: skip_value(c, depth + 1); return;
    default: c->is_bad = 1;
    }
}

/* A presence byte, then the value when it is 1 */
static void skip_present(Cursor* c) {
    uint64_t present = take(c, 1);
    if (present > 1) c->is_bad = 1;
    if (present == 1) skip_value(c, 0);
}

static void map_pledges(Cursor* c, FlowMap* m) {
    m->npledges = (uint32_t)take(c, 4);
    if (m->npledges > MAX_PLEDGES) c->is_bad = 1;
    for (uint32_t i = 0; i < m->npledges && !c->is_bad; i++) {
        m->stamp_at[i] = c->off;
        skip(c, 8 + 1 + 4);
        skip_present(c);
        m->retry_at[i] = c->off;
        uint64_t attempts = take(c, 4);
        uint64_t due = take(c, 8);
        if (attempts || due) m->has_retry = 1;
    }
}

/* Reads a whole version 5 blob; answers 0 for one that is not */
static int map_flow(const uint8_t* in, size_t len, FlowMap* m) {
    Cursor c = { in, len, 0, 0 };
    memset(m, 0, sizeof(*m));
    if (len < 8 || memcmp(in, "GFLW", 4) != 0) return 0;
    skip(&c, 4);
    if (take(&c, 4) != CROSS_BLOB_NEWEST) return 0;
    skip(&c, 8 + 1 + 4);
    map_pledges(&c, m);
    m->nsubs = (uint32_t)take(&c, 4);
    m->subs_at = c.off;
    skip(&c, (uint64_t)m->nsubs * 8);
    uint32_t nremedies = (uint32_t)take(&c, 4);
    for (uint32_t r = 0; r < nremedies && !c.is_bad; r++) {
        skip(&c, 1 + 4 + 1);
        skip_present(&c);
    }
    m->tail_at = c.off;
    m->has_course = take(&c, 1) != 0;
    if (c.is_bad) return 0;
    return m->has_course || c.off == len;
}

/* A stamp the way version 4 and older spell not yet eligible */
static void put_stamp(uint8_t* at, const uint8_t* stamp, uint32_t index) {
    int64_t value;
    memcpy(&value, stamp, 8);
    if (value == INT64_MIN) value = -(int64_t)(1 + index);
    for (int i = 0; i < 8; i++) at[i] = (uint8_t)((uint64_t)value >> (8 * i));
}

static size_t put_pledges(const uint8_t* in, const FlowMap* m, int version, uint8_t* out, size_t n) {
    for (uint32_t i = 0; i < m->npledges; i++) {
        size_t body = m->retry_at[i] - m->stamp_at[i] - 8;
        put_stamp(out + n, in + m->stamp_at[i], i);
        memcpy(out + n + 8, in + m->stamp_at[i] + 8, body);
        n += 8 + body;
        if (version == 2) continue;
        memcpy(out + n, in + m->retry_at[i], 12);
        n += 12;
    }
    return n;
}

int cross_flow_older(const uint8_t* in, size_t len, int version, uint8_t* out, size_t* out_len) {
    FlowMap m;
    if (!map_flow(in, len, &m)) return 0;
    if (m.has_course && version < 4) version = 4;
    if (m.has_retry && version < 3) version = 3;
    size_t head = m.npledges ? m.stamp_at[0] : m.subs_at - 4;
    memcpy(out, in, head);
    out[4] = (uint8_t)version;
    size_t n = put_pledges(in, &m, version, out, head);
    memcpy(out + n, in + m.subs_at - 4, 4);
    n += 4;
    for (uint32_t k = 0; k < m.nsubs; k++, n += 8) put_stamp(out + n, in + m.subs_at + 8 * k, k);
    size_t rest_at = m.subs_at + 8 * (size_t)m.nsubs;
    size_t rest_end = version >= 4 ? len : m.tail_at;
    memcpy(out + n, in + rest_at, rest_end - rest_at);
    *out_len = n + rest_end - rest_at;
    return version;
}
